/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot
 *
 * Host unit test for the 5 GHz Wi-Fi unlock.
 *
 * Build (Windows, zig cc):
 *   zig cc -std=c11 -O1 -Wall -Wextra -UNDEBUG \
 *       -I modules/wifi5g modules/wifi5g/tests/test_wifi5g.c -o test_wifi5g.exe
 *
 * -UNDEBUG is mandatory: without it assert() is compiled away and the test
 * passes while checking nothing.
 *
 * The test links the REAL pilot_wifi5g_tool.c and pilot_wifi5g_common.c. What
 * is faked is the camera behind the PilotWifi5gHal seam: a sparse address space
 * holding the three patch sites, a fake /proc/self/maps text buffer, and a fake
 * /usr/lib whose files hash to the expected constants. Everything the module
 * decides — the guards, the ordering, the rollback — runs unchanged.
 */
#define _GNU_SOURCE
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../pilot_wifi5g_tool.c"
#include "../pilot_wifi5g_common.c"

static int g_checks;
static int g_failed;

#define CHECK(cond, ...)                                                       \
    do {                                                                       \
        g_checks++;                                                            \
        if (cond) {                                                            \
            printf("  ok   ");                                                 \
        } else {                                                               \
            g_failed++;                                                        \
            printf("  FAIL ");                                                 \
        }                                                                      \
        printf(__VA_ARGS__);                                                   \
        printf("\n");                                                          \
    } while (0)

/* ---------- Fake address space ------------------------------------------ */

/* Three sites, deliberately in different page classes so a write that used the
 * wrong mprotect flags would be caught by the fake. */
#define FAKE_WLAN_BASE 0x0000007f00000000ull
#define FAKE_WLAN_VA   (FAKE_WLAN_BASE + WIFI5G_WLAN_OFF)

#define FAKE_NETS_BASE 0x0000007f10000000ull
#define FAKE_NETS_VA   (FAKE_NETS_BASE + WIFI5G_NETS_OFF)

/* The fake maps text. Realistic enough to exercise the parser: anonymous
 * regions, a device node, a library with several segments, and an unrelated
 * library whose name contains one of ours as a substring.
 *
 * The appFw segments mirror the real ELF's two PT_LOADs, because the .bss band
 * pair sits at VA 0x08D7EB00 — about 148 MB into the image, far past the end
 * of the file (89 MB) and inside the second LOAD's memsz tail
 * (0x04499aa0..0x148e8bc0). A fake that only mapped the first few megabytes
 * would make every band check report `band_unmapped` and the whole suite would
 * go quietly red — which is exactly what happened the first time. */
#define FAKE_APPFW_BASE 0x0000005f00000000ull
#define FAKE_BAND_VA1   (FAKE_APPFW_BASE + WIFI5G_BAND_VA1)
#define FAKE_BAND_VA2   (FAKE_APPFW_BASE + WIFI5G_BAND_VA2)

static const char *const k_fake_maps =
    "5f00000000-5f04489000 r-xp 00000000 00:1a 1234 /usr/lib/appFw.so\n"
    "5f04499000-5f148e9000 rw-p 04499000 00:1a 1234 /usr/lib/appFw.so\n"
    "7f00000000-7f00010000 r-xp 00000000 00:1a 2345 /usr/lib/libWlanResource.so\n"
    "7f00010000-7f00020000 r--p 00010000 00:1a 2345 /usr/lib/libWlanResource.so\n"
    "7f10000000-7f10100000 r-xp 00000000 00:1a 3456 /usr/lib/libNetService.so\n"
    "7f10100000-7f10110000 r--p 00100000 00:1a 3456 /usr/lib/libNetService.so\n"
    /* A decoy: same basename, different directory. The suffix match must NOT
     * accept this one, because it is a different file with a different
     * layout — and a bare substring match would happily take it. */
    "7f20000000-7f20010000 r-xp 00000000 00:1a 4567 /opt/old/libNetService.so\n"
    "7ffc000000-7ffc021000 rw-p 00000000 00:00 0 [stack]\n"
    "ffff80000000-ffff80001000 r-xp 00000000 00:00 0 /dev/nflasha15\n";

static uint8_t  g_wlan_bytes[8];
static uint8_t  g_nets_bytes[8];
static uint32_t g_band[2];

/* Fault injection knobs. */
static int g_fail_write_wlan;
static int g_fail_write_nets;
static int g_fail_write_band;
static int g_fail_write_band_second;
static int g_fail_read_band;
static int g_fail_hash_wlan;
static int g_fail_hash_nets;
static uint64_t g_wlan_disk_size;
static uint64_t g_nets_disk_size;
static int g_wlan_disk_corrupt;
static int g_nets_disk_corrupt;
static char g_maps_override[8192];
static int  g_use_maps_override;

static void fake_reset_sites(void)
{
    memcpy(g_wlan_bytes, k_wifi5g_wlan_stock, 8);
    memcpy(g_nets_bytes, k_wifi5g_nets_stock, 8);
    g_band[0] = 0;
    g_band[1] = 0;
}

static void fake_reset_faults(void)
{
    g_fail_write_wlan = 0;
    g_fail_write_nets = 0;
    g_fail_write_band = 0;
    g_fail_write_band_second = 0;
    g_fail_read_band = 0;
    g_fail_hash_wlan = 0;
    g_fail_hash_nets = 0;
    g_wlan_disk_size = WIFI5G_WLAN_SIZE;
    g_nets_disk_size = WIFI5G_NETS_SIZE;
    g_wlan_disk_corrupt = 0;
    g_nets_disk_corrupt = 0;
    g_maps_override[0] = '\0';
    g_use_maps_override = 0;
}

static void fake_reset_all(void)
{
    fake_reset_sites();
    fake_reset_faults();
    wifi5g_reset_cache();
}

/* ---------- HAL implementation ------------------------------------------ */

static size_t fake_read_maps(char *buf, size_t cap)
{
    const char *src = g_use_maps_override ? g_maps_override : k_fake_maps;
    size_t n = strlen(src);
    if (n + 1u > cap)
        return 0;
    memcpy(buf, src, n);
    buf[n] = '\0';
    return n;
}

static int fake_hash_file(const char *path, uint64_t *size_out, uint8_t digest[32])
{
    if (wifi5g_path_ends_with(path, WIFI5G_WLAN_SONAME)) {
        if (g_fail_hash_wlan)
            return 0;
        *size_out = g_wlan_disk_size;
        memcpy(digest, k_wifi5g_wlan_sha256, 32);
        if (g_wlan_disk_corrupt)
            digest[0] ^= 0xFFu;
        return 1;
    }
    if (wifi5g_path_ends_with(path, WIFI5G_NETS_SONAME)) {
        if (g_fail_hash_nets)
            return 0;
        *size_out = g_nets_disk_size;
        memcpy(digest, k_wifi5g_nets_sha256, 32);
        if (g_nets_disk_corrupt)
            digest[0] ^= 0xFFu;
        return 1;
    }
    return 0;
}

static int fake_read_va(uint64_t va, void *dst, size_t len)
{
    if (va == FAKE_WLAN_VA && len == 8u) {
        memcpy(dst, g_wlan_bytes, 8);
        return 1;
    }
    if (va == FAKE_NETS_VA && len == 8u) {
        memcpy(dst, g_nets_bytes, 8);
        return 1;
    }
    if (va == FAKE_BAND_VA1 && len == 4u) {
        if (g_fail_read_band)
            return 0;
        memcpy(dst, &g_band[0], 4);
        return 1;
    }
    if (va == FAKE_BAND_VA2 && len == 4u) {
        if (g_fail_read_band)
            return 0;
        memcpy(dst, &g_band[1], 4);
        return 1;
    }
    return 0;
}

static int fake_write_va(uint64_t va, const void *src, size_t len, int is_code)
{
    (void)is_code;
    if (va == FAKE_WLAN_VA && len == 8u) {
        if (g_fail_write_wlan)
            return 0;
        memcpy(g_wlan_bytes, src, 8);
        return 1;
    }
    if (va == FAKE_NETS_VA && len == 8u) {
        if (g_fail_write_nets)
            return 0;
        memcpy(g_nets_bytes, src, 8);
        return 1;
    }
    return 0;
}

static int fake_write_u32(uint64_t va, uint32_t value)
{
    if (va == FAKE_BAND_VA1) {
        if (g_fail_write_band)
            return 0;
        g_band[0] = value;
        return 1;
    }
    if (va == FAKE_BAND_VA2) {
        /* A second-word failure models a torn .bss pair, which is what the
         * rollback path exists for. */
        if (g_fail_write_band || g_fail_write_band_second)
            return 0;
        g_band[1] = value;
        return 1;
    }
    return 0;
}

static const PilotWifi5gHal g_fake_hal = {
    .read_maps = fake_read_maps,
    .hash_file = fake_hash_file,
    .read_va   = fake_read_va,
    .write_va  = fake_write_va,
    .write_u32 = fake_write_u32,
    .ctx       = NULL,
};

/* ---------- Tests -------------------------------------------------------- */

static void test_sha256_vectors(void)
{
    uint8_t d[32];
    /* FIPS 180-4 / NIST examples. */
    static const uint8_t empty_sha[32] = {
        0xe3, 0xb0, 0xc4, 0x42, 0x98, 0xfc, 0x1c, 0x14,
        0x9a, 0xfb, 0xf4, 0xc8, 0x99, 0x6f, 0xb9, 0x24,
        0x27, 0xae, 0x41, 0xe4, 0x64, 0x9b, 0x93, 0x4c,
        0xa4, 0x95, 0x99, 0x1b, 0x78, 0x52, 0xb8, 0x55
    };
    static const uint8_t abc_sha[32] = {
        0xba, 0x78, 0x16, 0xbf, 0x8f, 0x01, 0xcf, 0xea,
        0x41, 0x41, 0x40, 0xde, 0x5d, 0xae, 0x22, 0x23,
        0xb0, 0x03, 0x61, 0xa3, 0x96, 0x17, 0x7a, 0x9c,
        0xb4, 0x10, 0xff, 0x61, 0xf2, 0x00, 0x15, 0xad
    };

    printf("sha256\n");
    wifi5g_sha256("", 0, d);
    CHECK(memcmp(d, empty_sha, 32) == 0, "empty string matches the NIST vector");

    wifi5g_sha256("abc", 3, d);
    CHECK(memcmp(d, abc_sha, 32) == 0, "\"abc\" matches the NIST vector");

    /* A 56-byte message is the boundary case: it needs a second block for the
     * padding and the length, which is where a sloppy final() breaks.
     * SHA-256("a" * 56) = b35439a4 ac6f0948 b6d6f9e3 c6af0f5f
     *                     590ce20f 1bde7090 ef797068 6ec6738a */
    {
        static const uint8_t want[32] = {
            0xb3, 0x54, 0x39, 0xa4, 0xac, 0x6f, 0x09, 0x48,
            0xb6, 0xd6, 0xf9, 0xe3, 0xc6, 0xaf, 0x0f, 0x5f,
            0x59, 0x0c, 0xe2, 0x0f, 0x1b, 0xde, 0x70, 0x90,
            0xef, 0x79, 0x70, 0x68, 0x6e, 0xc6, 0x73, 0x8a
        };
        uint8_t buf[56];
        memset(buf, 'a', sizeof(buf));
        wifi5g_sha256(buf, sizeof(buf), d);
        CHECK(memcmp(d, want, 32) == 0, "56-byte message matches the NIST vector (padding boundary)");
    }

    /* Streaming in odd-sized chunks must equal the one-shot result, otherwise
     * the 946 KB file hash would silently differ from a whole-buffer hash. */
    {
        static uint8_t big[1000];
        uint8_t one[32], chunked[32];
        Wifi5gSha256 ctx;
        size_t i;

        for (i = 0; i < sizeof(big); i++)
            big[i] = (uint8_t)(i * 7u + 3u);
        wifi5g_sha256(big, sizeof(big), one);

        wifi5g_sha256_init(&ctx);
        for (i = 0; i < sizeof(big); i += 13u) {
            size_t n = sizeof(big) - i;
            if (n > 13u)
                n = 13u;
            wifi5g_sha256_update(&ctx, big + i, n);
        }
        wifi5g_sha256_final(&ctx, chunked);
        CHECK(memcmp(one, chunked, 32) == 0, "chunked update equals one-shot");
    }
}

static void test_maps_parse(void)
{
    Wifi5gMaps maps;
    uint32_t n;
    uint64_t va;
    char path[WIFI5G_PATH_MAX];

    printf("maps parse\n");
    n = wifi5g_maps_parse(k_fake_maps, strlen(k_fake_maps), &maps);
    CHECK(n == 9u, "all nine fake mappings parsed (got %u)", n);
    CHECK(maps.entries[0].prot == (WIFI5G_PROT_R | WIFI5G_PROT_X),
          "appFw text segment is r-x");
    CHECK(maps.entries[1].prot == (WIFI5G_PROT_R | WIFI5G_PROT_W),
          "appFw data/.bss segment is rw-");
    CHECK(maps.entries[0].file_off == 0, "file offset column read");
    CHECK(maps.entries[1].file_off == 0x4499000, "non-zero file offset read");
    CHECK(strcmp(maps.entries[0].path, "/usr/lib/appFw.so") == 0, "path extracted");
    CHECK(strcmp(maps.entries[7].path, "") == 0, "anonymous mapping has no path");

    /* The decoy must not be selected. */
    va = wifi5g_maps_find(&maps, WIFI5G_NETS_SONAME, WIFI5G_NETS_OFF,
                          WIFI5G_NETS_LEN, WIFI5G_PROT_R | WIFI5G_PROT_X,
                          NULL, path, sizeof(path));
    CHECK(va == FAKE_NETS_VA, "library resolved to the /usr/lib copy, not the decoy");
    CHECK(strcmp(path, "/usr/lib/libNetService.so") == 0, "reported path is the real one");

    /* The .bss band pair must resolve inside a writable appFw mapping. This is
     * the assertion that would have caught the fake being too small. */
    va = wifi5g_maps_find(&maps, "/appFw.so", 0, 1, WIFI5G_PROT_R, NULL, NULL, 0);
    CHECK(va == FAKE_APPFW_BASE, "appFw load base resolved (got %llx)",
          (unsigned long long)va);
    {
        uint8_t prot = 0;
        CHECK(wifi5g_maps_addr_prot(&maps, FAKE_BAND_VA1, &prot) == 1,
              "band word 1 is mapped");
        CHECK(prot == (WIFI5G_PROT_R | WIFI5G_PROT_W), "band word 1 is writable");
        CHECK(wifi5g_maps_addr_prot(&maps, FAKE_BAND_VA2, &prot) == 1,
              "band word 2 is mapped");
        CHECK(prot == (WIFI5G_PROT_R | WIFI5G_PROT_W), "band word 2 is writable");
    }

    /* A slice that would straddle two segments must be refused outright.
     * The r-xp wlan segment is 64 KB, so a slice ending exactly at its last
     * byte is legal and one byte further is not. */
    va = wifi5g_maps_find(&maps, WIFI5G_WLAN_SONAME, 0x0FFF8u, 8u,
                          WIFI5G_PROT_R | WIFI5G_PROT_X, NULL, NULL, 0);
    CHECK(va != 0, "a slice ending exactly at the segment end is accepted");
    va = wifi5g_maps_find(&maps, WIFI5G_WLAN_SONAME, 0x0FFFCu, 8u,
                          WIFI5G_PROT_R | WIFI5G_PROT_X, NULL, NULL, 0);
    CHECK(va == 0, "a slice overrunning the segment is refused");

    /* A non-executable mapping must not satisfy an R+X request. */
    va = wifi5g_maps_find(&maps, WIFI5G_WLAN_SONAME, 0x10000u, 8u,
                          WIFI5G_PROT_R | WIFI5G_PROT_X, NULL, NULL, 0);
    CHECK(va == 0, "a read-only mapping does not satisfy an executable request");

    /* Malformed lines must be skipped, not abort the parse. */
    {
        static const char noisy[] =
            "garbage\n"
            "7f00000000-7f00010000 r-xp 00000000 00:1a 1 /usr/lib/libWlanResource.so\n"
            "not-hex-at-all\n"
            "7f10000000-7f10100000 r-xp 00000000 00:1a 2 /usr/lib/libNetService.so\n";
        Wifi5gMaps m2;
        uint32_t n2 = wifi5g_maps_parse(noisy, sizeof(noisy) - 1u, &m2);
        CHECK(n2 == 2u, "malformed lines skipped, good ones kept (got %u)", n2);
    }

    /* A CRLF buffer must parse: buffers captured elsewhere carry them. */
    {
        static const char crlf[] =
            "7f00000000-7f00010000 r-xp 00000000 00:1a 1 /usr/lib/libWlanResource.so\r\n";
        Wifi5gMaps m3;
        uint32_t n3 = wifi5g_maps_parse(crlf, sizeof(crlf) - 1u, &m3);
        CHECK(n3 == 1u && strcmp(m3.entries[0].path, "/usr/lib/libWlanResource.so") == 0,
              "CRLF line parsed with a clean path");
    }

    CHECK(wifi5g_path_ends_with("/usr/lib/libNetService.so", "/libNetService.so"),
          "suffix with leading slash matches");
    CHECK(!wifi5g_path_ends_with("/opt/old/libNetService.so.bak", "/libNetService.so"),
          "a longer filename with the same stem is not matched");
    CHECK(!wifi5g_path_ends_with("/opt/libNetServiceX.so", "/libNetService.so"),
          "a different library with a similar name is not matched");
    CHECK(!wifi5g_path_ends_with("/usr/lib/libNetService.so", ""),
          "an empty suffix never matches");
}

static void test_status_stock(void)
{
    char detail[128];
    PilotWifi5gWhy why = PILOT_WIFI5G_WHY_NONE;
    PilotWifi5gState st;

    printf("status on a stock body\n");
    fake_reset_all();

    st = wifi5g_status(&g_fake_hal, detail, sizeof(detail), &why);
    CHECK(st == PILOT_WIFI5G_STATE_STOCK, "state is stock (got %s)", wifi5g_state_name(st));
    CHECK(why == PILOT_WIFI5G_WHY_NONE, "no failure reason");
    CHECK(strstr(detail, "wlan=stock") != NULL, "detail reports wlan stock");
    CHECK(strstr(detail, "band_stock=known") != NULL,
          "the .bss stock value was recorded from a stock body");
    /* Probing must not have written anything. */
    CHECK(memcmp(g_wlan_bytes, k_wifi5g_wlan_stock, 8) == 0, "probe left wlan untouched");
    CHECK(memcmp(g_nets_bytes, k_wifi5g_nets_stock, 8) == 0, "probe left nets untouched");
    CHECK(g_band[0] == 0 && g_band[1] == 0, "probe left the band pair untouched");
}

static void test_apply_revert_roundtrip(void)
{
    char detail[128];
    PilotWifi5gWhy why = PILOT_WIFI5G_WHY_NONE;

    printf("apply / revert round trip\n");
    fake_reset_all();

    CHECK(wifi5g_apply(&g_fake_hal, detail, sizeof(detail), &why) == 1,
          "apply succeeded (%s)", wifi5g_why_name(why));
    CHECK(memcmp(g_wlan_bytes, k_wifi5g_wlan_new, 8) == 0, "wlan site patched");
    CHECK(memcmp(g_nets_bytes, k_wifi5g_nets_new, 8) == 0, "nets site patched");
    CHECK(g_band[0] == 1u && g_band[1] == 1u, "band pair set to 1");

    CHECK(wifi5g_status(&g_fake_hal, detail, sizeof(detail), &why) ==
          PILOT_WIFI5G_STATE_APPLIED, "status reports applied");

    /* Applying twice must be a no-op, not a double write. */
    {
        uint8_t before[8];
        memcpy(before, g_wlan_bytes, 8);
        CHECK(wifi5g_apply(&g_fake_hal, detail, sizeof(detail), &why) == 1,
              "second apply succeeds");
        CHECK(memcmp(before, g_wlan_bytes, 8) == 0, "second apply did not rewrite wlan");
        CHECK(strstr(detail, "wrote=000") != NULL,
              "second apply reports zero writes (detail=%s)", detail);
    }

    CHECK(wifi5g_revert(&g_fake_hal, detail, sizeof(detail), &why) == 1,
          "revert succeeded (%s)", wifi5g_why_name(why));
    CHECK(memcmp(g_wlan_bytes, k_wifi5g_wlan_stock, 8) == 0, "wlan site restored");
    CHECK(memcmp(g_nets_bytes, k_wifi5g_nets_stock, 8) == 0, "nets site restored");
    CHECK(g_band[0] == 0u && g_band[1] == 0u, "band pair restored to the recorded stock");

    CHECK(wifi5g_status(&g_fake_hal, detail, sizeof(detail), &why) ==
          PILOT_WIFI5G_STATE_STOCK, "status reports stock again");
}

static void test_band_stock_nonzero(void)
{
    char detail[128];
    PilotWifi5gWhy why = PILOT_WIFI5G_WHY_NONE;

    printf("non-zero stock band value\n");
    fake_reset_all();
    g_band[0] = 2u;
    g_band[1] = 2u;

    CHECK(wifi5g_apply(&g_fake_hal, detail, sizeof(detail), &why) == 1, "apply succeeded");
    CHECK(g_band[0] == 1u && g_band[1] == 1u, "band set to 1");
    CHECK(wifi5g_revert(&g_fake_hal, detail, sizeof(detail), &why) == 1, "revert succeeded");
    CHECK(g_band[0] == 2u && g_band[1] == 2u,
          "band restored to the observed 2, not to a hard-coded 0");
}

static void test_band_stock_unknown(void)
{
    char detail[128];
    PilotWifi5gWhy why = PILOT_WIFI5G_WHY_NONE;

    printf("band value unknown (body already patched at first sight)\n");
    fake_reset_all();
    /* Something else patched the code sites before we ever probed, so the
     * original band value was never observed. Revert must NOT write 1 back
     * as "stock". */
    memcpy(g_wlan_bytes, k_wifi5g_wlan_new, 8);
    memcpy(g_nets_bytes, k_wifi5g_nets_new, 8);
    g_band[0] = 1u;
    g_band[1] = 1u;

    CHECK(wifi5g_status(&g_fake_hal, detail, sizeof(detail), &why) ==
          PILOT_WIFI5G_STATE_APPLIED, "status reports applied");
    CHECK(strstr(detail, "band_stock=unknown") != NULL,
          "the module knows it never saw the stock band value (detail=%s)", detail);

    CHECK(wifi5g_revert(&g_fake_hal, detail, sizeof(detail), &why) == 1, "revert succeeded");
    CHECK(memcmp(g_wlan_bytes, k_wifi5g_wlan_stock, 8) == 0, "wlan restored");
    CHECK(memcmp(g_nets_bytes, k_wifi5g_nets_stock, 8) == 0, "nets restored");
    CHECK(g_band[0] == 1u && g_band[1] == 1u,
          "band left alone rather than recording our own 1 as stock");
    CHECK(strstr(detail, "left_alone") != NULL, "detail says the band was left alone");
}

static void test_disk_guards(void)
{
    char detail[128];
    PilotWifi5gWhy why = PILOT_WIFI5G_WHY_NONE;
    PilotWifi5gState st;

    printf("disk image guards\n");

    fake_reset_all();
    g_fail_hash_wlan = 1;
    st = wifi5g_status(&g_fake_hal, detail, sizeof(detail), &why);
    CHECK(st == PILOT_WIFI5G_STATE_UNAVAILABLE, "unreadable wlan image -> unavailable");
    CHECK(why == PILOT_WIFI5G_WHY_WLAN_DISK_OPEN, "reason is wlan_disk_open (%s)",
          wifi5g_why_name(why));
    CHECK(wifi5g_apply(&g_fake_hal, detail, sizeof(detail), &why) == 0,
          "apply refuses when the image cannot be hashed");
    CHECK(memcmp(g_wlan_bytes, k_wifi5g_wlan_stock, 8) == 0, "nothing was written");

    fake_reset_all();
    g_wlan_disk_size = WIFI5G_WLAN_SIZE + 1u;
    st = wifi5g_status(&g_fake_hal, detail, sizeof(detail), &why);
    CHECK(st == PILOT_WIFI5G_STATE_UNAVAILABLE, "size mismatch -> unavailable");
    CHECK(why == PILOT_WIFI5G_WHY_WLAN_DISK_SIZE, "reason is wlan_disk_size");

    fake_reset_all();
    g_nets_disk_corrupt = 1;
    st = wifi5g_status(&g_fake_hal, detail, sizeof(detail), &why);
    CHECK(st == PILOT_WIFI5G_STATE_UNAVAILABLE, "hash mismatch -> unavailable");
    CHECK(why == PILOT_WIFI5G_WHY_NETS_DISK_HASH, "reason is nets_disk_hash");

    /* The hash result is cached, so a second failure of the same kind would
     * otherwise be masked. Verify the cache actually holds. */
    fake_reset_all();
    CHECK(wifi5g_status(&g_fake_hal, detail, sizeof(detail), &why) ==
          PILOT_WIFI5G_STATE_STOCK, "baseline probe is stock");
    g_nets_disk_corrupt = 1;
    st = wifi5g_status(&g_fake_hal, detail, sizeof(detail), &why);
    CHECK(st == PILOT_WIFI5G_STATE_STOCK,
          "a verified image is not re-hashed (cached), got %s", wifi5g_state_name(st));
}

static void test_foreign_bytes(void)
{
    char detail[128];
    PilotWifi5gWhy why = PILOT_WIFI5G_WHY_NONE;
    PilotWifi5gState st;

    printf("foreign bytes at a site\n");

    fake_reset_all();
    memset(g_wlan_bytes, 0xAA, 8);
    st = wifi5g_status(&g_fake_hal, detail, sizeof(detail), &why);
    CHECK(st == PILOT_WIFI5G_STATE_CONFLICT, "foreign wlan bytes -> conflict");
    CHECK(why == PILOT_WIFI5G_WHY_WLAN_FOREIGN, "reason is wlan_foreign_bytes");
    CHECK(wifi5g_apply(&g_fake_hal, detail, sizeof(detail), &why) == 0, "apply refuses");
    CHECK(g_wlan_bytes[0] == 0xAA, "foreign bytes were not overwritten");

    fake_reset_all();
    memset(g_nets_bytes, 0x55, 8);
    st = wifi5g_status(&g_fake_hal, detail, sizeof(detail), &why);
    CHECK(st == PILOT_WIFI5G_STATE_CONFLICT, "foreign nets bytes -> conflict");
    CHECK(why == PILOT_WIFI5G_WHY_NETS_FOREIGN, "reason is nets_foreign_bytes");
}

static void test_torn_state(void)
{
    char detail[128];
    PilotWifi5gWhy why = PILOT_WIFI5G_WHY_NONE;
    PilotWifi5gState st;

    printf("torn state (one site patched, one stock)\n");
    fake_reset_all();
    memcpy(g_wlan_bytes, k_wifi5g_wlan_new, 8);

    st = wifi5g_status(&g_fake_hal, detail, sizeof(detail), &why);
    CHECK(st == PILOT_WIFI5G_STATE_PARTIAL, "one patched site -> partial (got %s)",
          wifi5g_state_name(st));

    /* A torn state is repairable in both directions. Only the nets site needs
     * writing (wlan is already patched); the band is 0 on this body so it is
     * written too, which is why the flag string is 011 and not 010. */
    CHECK(wifi5g_apply(&g_fake_hal, detail, sizeof(detail), &why) == 1,
          "apply repairs the torn state");
    CHECK(memcmp(g_wlan_bytes, k_wifi5g_wlan_new, 8) == 0, "wlan already patched");
    CHECK(memcmp(g_nets_bytes, k_wifi5g_nets_new, 8) == 0, "nets now patched");
    CHECK(g_band[0] == 1u && g_band[1] == 1u, "band set to 1");
    CHECK(strstr(detail, "wrote=011") != NULL,
          "wlan was not rewritten, nets and band were (detail=%s)", detail);

    CHECK(wifi5g_revert(&g_fake_hal, detail, sizeof(detail), &why) == 1, "revert works");
    CHECK(memcmp(g_wlan_bytes, k_wifi5g_wlan_stock, 8) == 0, "wlan restored");
    CHECK(memcmp(g_nets_bytes, k_wifi5g_nets_stock, 8) == 0, "nets restored");
}

static void test_band_guards(void)
{
    char detail[128];
    PilotWifi5gWhy why = PILOT_WIFI5G_WHY_NONE;
    PilotWifi5gState st;

    printf("band pair guards\n");

    /* Two words that disagree mean the pair is not what we think it is. */
    fake_reset_all();
    g_band[0] = 0;
    g_band[1] = 1;
    st = wifi5g_status(&g_fake_hal, detail, sizeof(detail), &why);
    CHECK(st == PILOT_WIFI5G_STATE_UNAVAILABLE, "mismatched band pair -> unavailable");
    CHECK(why == PILOT_WIFI5G_WHY_BAND_MISMATCH, "reason is band_words_differ");
    CHECK(wifi5g_apply(&g_fake_hal, detail, sizeof(detail), &why) == 0, "apply refuses");
    CHECK(memcmp(g_wlan_bytes, k_wifi5g_wlan_stock, 8) == 0,
          "refusing on the band guard still wrote no code");

    /* Out-of-range means the same. */
    fake_reset_all();
    g_band[0] = 9;
    g_band[1] = 9;
    st = wifi5g_status(&g_fake_hal, detail, sizeof(detail), &why);
    CHECK(st == PILOT_WIFI5G_STATE_UNAVAILABLE, "out-of-range band -> unavailable");
    CHECK(why == PILOT_WIFI5G_WHY_BAND_RANGE, "reason is band_out_of_range");

    /* An unreadable band must not be silently treated as 0. */
    fake_reset_all();
    g_fail_read_band = 1;
    st = wifi5g_status(&g_fake_hal, detail, sizeof(detail), &why);
    CHECK(st == PILOT_WIFI5G_STATE_UNAVAILABLE, "unreadable band -> unavailable");
    CHECK(why == PILOT_WIFI5G_WHY_BAND_UNMAPPED, "reason is band_unmapped");
}

static void test_missing_mappings(void)
{
    char detail[128];
    PilotWifi5gWhy why = PILOT_WIFI5G_WHY_NONE;
    PilotWifi5gState st;

    printf("missing mappings\n");

    fake_reset_all();
    g_use_maps_override = 1;
    snprintf(g_maps_override, sizeof(g_maps_override), "%s",
             "7ffc000000-7ffc021000 rw-p 00000000 00:00 0 [stack]\n");
    st = wifi5g_status(&g_fake_hal, detail, sizeof(detail), &why);
    CHECK(st == PILOT_WIFI5G_STATE_UNAVAILABLE, "no libraries mapped -> unavailable");
    CHECK(why == PILOT_WIFI5G_WHY_WLAN_NOT_MAPPED, "reason is wlan_not_mapped (%s)",
          wifi5g_why_name(why));

    /* Everything except appFw.so: the code sites resolve but the band cannot,
     * and a half feature must not be applied. */
    fake_reset_all();
    g_use_maps_override = 1;
    snprintf(g_maps_override, sizeof(g_maps_override),
             "7f00000000-7f00010000 r-xp 00000000 00:1a 2345 /usr/lib/libWlanResource.so\n"
             "7f10000000-7f10100000 r-xp 00000000 00:1a 3456 /usr/lib/libNetService.so\n");
    st = wifi5g_status(&g_fake_hal, detail, sizeof(detail), &why);
    CHECK(st == PILOT_WIFI5G_STATE_UNAVAILABLE, "no appFw -> unavailable");
    CHECK(why == PILOT_WIFI5G_WHY_APPFW_NOT_MAPPED, "reason is appfw_not_mapped");

    /* appFw present but its .bss read-only: writing 1 would fault, so refuse. */
    fake_reset_all();
    g_use_maps_override = 1;
    snprintf(g_maps_override, sizeof(g_maps_override),
             "7f00000000-7f00010000 r-xp 00000000 00:1a 2345 /usr/lib/libWlanResource.so\n"
             "7f10000000-7f10100000 r-xp 00000000 00:1a 3456 /usr/lib/libNetService.so\n"
             "5f0000000-600000000 r--p 00000000 00:1a 1234 /usr/lib/appFw.so\n");
    st = wifi5g_status(&g_fake_hal, detail, sizeof(detail), &why);
    CHECK(st == PILOT_WIFI5G_STATE_UNAVAILABLE, "read-only .bss -> unavailable");
    CHECK(why == PILOT_WIFI5G_WHY_BAND_NOT_WRITABLE, "reason is band_not_writable (%s)",
          wifi5g_why_name(why));

    /* An empty maps file is unreadable, not "nothing mapped". */
    fake_reset_all();
    g_use_maps_override = 1;
    g_maps_override[0] = '\0';
    st = wifi5g_status(&g_fake_hal, detail, sizeof(detail), &why);
    CHECK(st == PILOT_WIFI5G_STATE_UNAVAILABLE, "empty maps -> unavailable");
    CHECK(why == PILOT_WIFI5G_WHY_MAPS_UNREADABLE, "reason is maps_unreadable");
}

static void test_write_failure_rollback(void)
{
    char detail[128];
    PilotWifi5gWhy why = PILOT_WIFI5G_WHY_NONE;

    printf("write failure and rollback\n");

    /* Failure at site 1: nothing to roll back. */
    fake_reset_all();
    g_fail_write_wlan = 1;
    CHECK(wifi5g_apply(&g_fake_hal, detail, sizeof(detail), &why) == 0, "apply fails");
    CHECK(why == PILOT_WIFI5G_WHY_WRITE_FAILED, "reason is write_failed");
    CHECK(memcmp(g_nets_bytes, k_wifi5g_nets_stock, 8) == 0, "nets untouched");
    CHECK(g_band[0] == 0, "band untouched");

    /* Failure at site 2: site 1 must be rolled back. */
    fake_reset_all();
    g_fail_write_nets = 1;
    CHECK(wifi5g_apply(&g_fake_hal, detail, sizeof(detail), &why) == 0, "apply fails");
    CHECK(memcmp(g_wlan_bytes, k_wifi5g_wlan_stock, 8) == 0,
          "wlan rolled back to stock after the nets write failed");
    CHECK(memcmp(g_nets_bytes, k_wifi5g_nets_stock, 8) == 0, "nets still stock");
    CHECK(g_band[0] == 0 && g_band[1] == 0, "band untouched");
    CHECK(strstr(detail, "rolled_back") != NULL, "detail mentions the rollback");

    /* Failure on the SECOND band word: the first must be put back, otherwise
     * the body is left with a torn pair that the guard would later refuse. */
    fake_reset_all();
    g_fail_write_band_second = 1;
    CHECK(wifi5g_apply(&g_fake_hal, detail, sizeof(detail), &why) == 0, "apply fails");
    CHECK(g_band[0] == 0 && g_band[1] == 0,
          "band pair rolled back together (got %u/%u)",
          (unsigned)g_band[0], (unsigned)g_band[1]);
    CHECK(memcmp(g_wlan_bytes, k_wifi5g_wlan_stock, 8) == 0, "wlan rolled back");
    CHECK(memcmp(g_nets_bytes, k_wifi5g_nets_stock, 8) == 0, "nets rolled back");

    /* Same on the revert path. */
    fake_reset_all();
    CHECK(wifi5g_apply(&g_fake_hal, detail, sizeof(detail), &why) == 1, "apply ok");
    g_fail_write_band_second = 1;
    CHECK(wifi5g_revert(&g_fake_hal, detail, sizeof(detail), &why) == 0, "revert fails");
    CHECK(g_band[0] == 1u && g_band[1] == 1u,
          "band restored to the applied value on a failed revert (got %u/%u)",
          (unsigned)g_band[0], (unsigned)g_band[1]);
    CHECK(memcmp(g_wlan_bytes, k_wifi5g_wlan_new, 8) == 0,
          "wlan rolled back to patched on a failed revert");
}

static void test_offset_table_sanity(void)
{
    printf("offset table sanity\n");

    CHECK(WIFI5G_WLAN_LEN == 8u && WIFI5G_NETS_LEN == 8u, "both code sites are 8 bytes");
    CHECK(sizeof(k_wifi5g_wlan_stock) == 8u, "wlan stock pattern is 8 bytes");
    CHECK(sizeof(k_wifi5g_wlan_new) == 8u, "wlan patch pattern is 8 bytes");
    CHECK(memcmp(k_wifi5g_wlan_stock, k_wifi5g_wlan_new, 8u) != 0,
          "wlan stock and patch differ");
    CHECK(memcmp(k_wifi5g_nets_stock, k_wifi5g_nets_new, 8u) != 0,
          "nets stock and patch differ");

    /* Both sites are 4-byte aligned, which is what lets the writer use an
     * atomic u32 store instead of a byte loop. */
    CHECK((WIFI5G_WLAN_OFF & 3u) == 0u, "wlan offset is 4-byte aligned");
    CHECK((WIFI5G_NETS_OFF & 3u) == 0u, "nets offset is 4-byte aligned");

    /* The patched instructions must decode to what the comment claims. */
    {
        uint32_t w0 = (uint32_t)k_wifi5g_nets_new[0] |
                      ((uint32_t)k_wifi5g_nets_new[1] << 8) |
                      ((uint32_t)k_wifi5g_nets_new[2] << 16) |
                      ((uint32_t)k_wifi5g_nets_new[3] << 24);
        uint32_t w1 = (uint32_t)k_wifi5g_nets_new[4] |
                      ((uint32_t)k_wifi5g_nets_new[5] << 8) |
                      ((uint32_t)k_wifi5g_nets_new[6] << 16) |
                      ((uint32_t)k_wifi5g_nets_new[7] << 24);
        CHECK(w0 == 0x52800020u, "nets word 0 is `mov w0, #1` (got %08x)", w0);
        CHECK(w1 == 0xd65f03c0u, "nets word 1 is `ret` (got %08x)", w1);
    }
    {
        uint32_t w0 = (uint32_t)k_wifi5g_wlan_new[0] |
                      ((uint32_t)k_wifi5g_wlan_new[1] << 8) |
                      ((uint32_t)k_wifi5g_wlan_new[2] << 16) |
                      ((uint32_t)k_wifi5g_wlan_new[3] << 24);
        CHECK(w0 == 0x52800063u, "wlan word 0 is `mov w3, #3` (got %08x)", w0);
    }

    /* A 5 GHz body must not be left thinking it only has 2.4 GHz. */
    CHECK(WIFI5G_BAND_ON == 1u && WIFI5G_BAND_MAX == 2u,
          "band constants are 1 (on) and 2 (max legal stock)");
    CHECK(WIFI5G_BAND_VA2 == WIFI5G_BAND_VA1 + 4u, "the band pair is two adjacent u32");
}

static void test_null_hal(void)
{
    char detail[64];
    PilotWifi5gWhy why = PILOT_WIFI5G_WHY_NONE;

    printf("null / incomplete HAL\n");
    fake_reset_all();

    CHECK(wifi5g_status(NULL, detail, sizeof(detail), &why) == PILOT_WIFI5G_STATE_UNAVAILABLE,
          "null HAL -> unavailable");
    CHECK(wifi5g_apply(NULL, detail, sizeof(detail), &why) == 0, "null HAL apply fails");
    CHECK(wifi5g_revert(NULL, detail, sizeof(detail), &why) == 0, "null HAL revert fails");
    CHECK(wifi5g_read_band(NULL, NULL) == 0, "null HAL read_band fails");

    {
        PilotWifi5gHal partial = g_fake_hal;
        partial.write_u32 = NULL;
        CHECK(wifi5g_apply(&partial, detail, sizeof(detail), &why) == 0,
              "a HAL without write_u32 cannot apply");
        CHECK(why == PILOT_WIFI5G_WHY_MAPS_UNREADABLE, "reason names the missing HAL");
    }

    /* A NULL detail buffer must not be written to. */
    CHECK(wifi5g_status(&g_fake_hal, NULL, 0, &why) == PILOT_WIFI5G_STATE_STOCK,
          "status works with a NULL detail buffer");
}

static void test_why_names(void)
{
    printf("diagnostic tokens\n");
    CHECK(strcmp(wifi5g_why_name(PILOT_WIFI5G_WHY_NONE), "none") == 0, "none");
    CHECK(strcmp(wifi5g_why_name(PILOT_WIFI5G_WHY_WLAN_DISK_HASH), "wlan_disk_hash") == 0,
          "wlan_disk_hash");
    CHECK(strcmp(wifi5g_why_name((PilotWifi5gWhy)999), "unknown") == 0,
          "an unknown reason degrades instead of reading out of bounds");
    CHECK(strcmp(wifi5g_state_name((PilotWifi5gState)999), "unknown") == 0,
          "an unknown state degrades too");
}

/* The classification that decides whether the module writes the body off.
 *
 * Getting this wrong is what made the feature unusable on a real camera: the
 * two Wi-Fi libraries are only mapped once Wi-Fi has been switched on, and
 * treating "not mapped yet" as "unsupported" made a boot-time probe clear the
 * user's saved choice and refuse forever. */
static void test_why_is_transient(void)
{
    printf("transient vs permanent reasons\n");

    /* Not ready yet: the radio stack is down, so its libraries are absent. */
    CHECK(wifi5g_why_is_transient(PILOT_WIFI5G_WHY_WLAN_NOT_MAPPED) == 1,
          "libWlanResource not mapped is transient");
    CHECK(wifi5g_why_is_transient(PILOT_WIFI5G_WHY_NETS_NOT_MAPPED) == 1,
          "libNetService not mapped is transient");
    CHECK(wifi5g_why_is_transient(PILOT_WIFI5G_WHY_APPFW_NOT_MAPPED) == 1,
          "appFw not mapped yet is transient");
    CHECK(wifi5g_why_is_transient(PILOT_WIFI5G_WHY_MAPS_UNREADABLE) == 1,
          "an unreadable maps file is transient");

    /* Real statements about the body: retrying cannot change any of them. */
    CHECK(wifi5g_why_is_transient(PILOT_WIFI5G_WHY_NONE) == 0,
          "no reason is not transient");
    CHECK(wifi5g_why_is_transient(PILOT_WIFI5G_WHY_WLAN_FOREIGN) == 0,
          "foreign bytes at a site are permanent");
    CHECK(wifi5g_why_is_transient(PILOT_WIFI5G_WHY_NETS_FOREIGN) == 0,
          "foreign bytes at the other site are permanent");
    CHECK(wifi5g_why_is_transient(PILOT_WIFI5G_WHY_WLAN_DISK_HASH) == 0,
          "a different library image is permanent");
    CHECK(wifi5g_why_is_transient(PILOT_WIFI5G_WHY_WLAN_DISK_SIZE) == 0,
          "a different library size is permanent");
    CHECK(wifi5g_why_is_transient(PILOT_WIFI5G_WHY_BAND_MISMATCH) == 0,
          "band words that disagree are permanent");
    CHECK(wifi5g_why_is_transient(PILOT_WIFI5G_WHY_BAND_RANGE) == 0,
          "an out-of-range band value is permanent");
    CHECK(wifi5g_why_is_transient(PILOT_WIFI5G_WHY_BAND_NOT_WRITABLE) == 0,
          "a non-writable band page is permanent");
    CHECK(wifi5g_why_is_transient((PilotWifi5gWhy)999) == 0,
          "an unknown reason is treated as permanent, so it is not retried "
          "forever");
}

int main(void)
{
    printf("pilot_wifi5g host test\n\n");

    test_sha256_vectors();
    test_maps_parse();
    test_offset_table_sanity();
    test_status_stock();
    test_apply_revert_roundtrip();
    test_band_stock_nonzero();
    test_band_stock_unknown();
    test_disk_guards();
    test_foreign_bytes();
    test_torn_state();
    test_band_guards();
    test_missing_mappings();
    test_write_failure_rollback();
    test_null_hal();
    test_why_names();
    test_why_is_transient();

    printf("\n%d passed, %d failed\n", g_checks - g_failed, g_failed);
    return g_failed ? 1 : 0;
}
