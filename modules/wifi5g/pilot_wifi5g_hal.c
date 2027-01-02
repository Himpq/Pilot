/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot
 *
 * 5 GHz Wi-Fi unlock for the ILCE-6700 (firmware 2.00).
 *
 * Camera-side HAL: the five operations pilot_wifi5g_tool.c reaches the body
 * through. Everything here is libc and mprotect — no raw syscalls, unlike the
 * Wildcard payload this was derived from, because a Pilot module is a normal
 * DSO inside the AP process and already has a libc.
 */
#define _GNU_SOURCE
#include "pilot_wifi5g.h"
#include "pilot_wifi5g_common.h"
#include "pilot_ap_hook.h"

#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

/* ---- /proc/self/maps ---------------------------------------------------- */

static size_t cam_read_maps(char *buf, size_t cap)
{
    FILE *f;
    size_t got = 0;

    if (!buf || cap < 2u)
        return 0;
    f = fopen("/proc/self/maps", "r");
    if (!f)
        return 0;
    /* fread rather than fgets: the caller wants the whole buffer in one piece
     * and the parser splits on newlines itself. */
    got = fread(buf, 1, cap - 1u, f);
    fclose(f);
    buf[got] = '\0';
    return got;
}

/* ---- Disk image hash ---------------------------------------------------- */

static int cam_hash_file(const char *path, uint64_t *size_out, uint8_t digest[32])
{
    FILE *f;
    Wifi5gSha256 ctx;
    static uint8_t chunk[4096];
    uint64_t total = 0;

    if (!path || !size_out || !digest)
        return 0;
    f = fopen(path, "rb");
    if (!f)
        return 0;

    wifi5g_sha256_init(&ctx);
    for (;;) {
        size_t n = fread(chunk, 1, sizeof(chunk), f);
        if (n)
            wifi5g_sha256_update(&ctx, chunk, n);
        total += (uint64_t)n;
        if (n < sizeof(chunk))
            break;
    }
    /* ferror() catches a short read caused by an I/O error, which would
     * otherwise hash a truncated file and pass the size check by accident. */
    if (ferror(f)) {
        fclose(f);
        *size_out = total;
        return 0;
    }
    fclose(f);
    wifi5g_sha256_final(&ctx, digest);
    *size_out = total;
    return 1;
}

/* ---- Memory access ------------------------------------------------------ */

static int cam_read_va(uint64_t va, void *dst, size_t len)
{
    const volatile uint8_t *src;
    uint8_t *out;
    size_t i;

    if (!va || !dst || !len)
        return 0;
    /* Read through a volatile pointer rather than memcpy: the compiler must not
     * be allowed to assume these bytes are unchanged between the verify pass
     * and the read-back, and it must not elide the read entirely. */
    src = (const volatile uint8_t *)(uintptr_t)va;
    out = (uint8_t *)dst;
    for (i = 0; i < len; i++)
        out[i] = src[i];
    return 1;
}

/* Write `len` bytes into a page that may be read-only or read-execute.
 *
 * The original protection is read back from /proc/self/maps and restored
 * exactly, rather than being reconstructed from the caller's `is_code` flag.
 * Both sites happen to be r-xp so the flag would have been right today, but a
 * reconstruction that guesses wrong strips a permission from a live page — and
 * a page that reads back correctly while missing PROT_EXEC is a crash waiting
 * for the next call through it. An unknown page is refused instead of guessed.
 *
 * `is_code` is kept for the icache flush decision, which genuinely does depend
 * on whether the bytes are instructions. */
static int cam_write_va(uint64_t va, const void *src, size_t len, int is_code)
{
    static char maps_buf[65536];
    Wifi5gMaps maps;
    uint64_t page;
    size_t span;
    int orig, rw, restored;
    uint8_t prot = 0;

    if (!va || !src || !len)
        return 0;

    if (!cam_read_maps(maps_buf, sizeof(maps_buf)) ||
        !wifi5g_maps_parse(maps_buf, strlen(maps_buf), &maps) ||
        !wifi5g_maps_addr_prot(&maps, va, &prot)) {
        return 0;
    }
    orig = PROT_READ;
    if (prot & WIFI5G_PROT_W)
        orig |= PROT_WRITE;
    if (prot & WIFI5G_PROT_X)
        orig |= PROT_EXEC;

    page = va & ~(PILOT_AP_PAGE_SIZE - 1ULL);
    span = (size_t)(((va - page) + len + PILOT_AP_PAGE_SIZE - 1ULL) &
                    ~(PILOT_AP_PAGE_SIZE - 1ULL));

    rw = orig | PROT_WRITE;
    if (mprotect((void *)(uintptr_t)page, span, rw) != 0)
        return 0;

    /* Both sites are 8 bytes at a 4-byte-aligned address, so two atomic u32
     * stores are strictly better than an 8-byte memcpy: an interrupt landing
     * mid-copy can never observe a half-written instruction pair. */
    if ((len & 3u) == 0u && (va & 3u) == 0u) {
        const uint8_t *s = (const uint8_t *)src;
        volatile uint32_t *d = (volatile uint32_t *)(uintptr_t)va;
        size_t i;
        for (i = 0; i < len; i += 4u) {
            uint32_t word = (uint32_t)s[i] | ((uint32_t)s[i + 1u] << 8) |
                            ((uint32_t)s[i + 2u] << 16) | ((uint32_t)s[i + 3u] << 24);
            __atomic_store_n(&d[i >> 2], word, __ATOMIC_RELEASE);
        }
    } else {
        memcpy((void *)(uintptr_t)va, src, len);
    }
    __asm__ volatile("dsb ish" ::: "memory");

    if (is_code)
        pilot_ap_flush_icache(va, len);

    /* Restoring the original protection is not optional: a page left writable
     * in a read-only mapping is a real defect even though the bytes are
     * correct, and it would also make a later mprotect look redundant. */
    restored = (mprotect((void *)(uintptr_t)page, span, orig) == 0);
    if (!restored)
        return 0;

    return memcmp((const void *)(uintptr_t)va, src, len) == 0;
}

static int cam_write_u32(uint64_t va, uint32_t value)
{
    /* The band words live in .bss, which is already rw-, so no mprotect is
     * needed — and calling one anyway would be a harmless no-op that hides
     * whether the mapping really was writable. */
    if (!va)
        return 0;
    __atomic_store_n((volatile uint32_t *)(uintptr_t)va, value, __ATOMIC_RELEASE);
    __asm__ volatile("dsb ish" ::: "memory");
    return *(const volatile uint32_t *)(uintptr_t)va == value;
}

static const PilotWifi5gHal g_camera_hal = {
    .read_maps = cam_read_maps,
    .hash_file = cam_hash_file,
    .read_va   = cam_read_va,
    .write_va  = cam_write_va,
    .write_u32 = cam_write_u32,
    .ctx       = NULL,
};

const PilotWifi5gHal *wifi5g_camera_hal(void)
{
    return &g_camera_hal;
}
