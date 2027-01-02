/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot
 *
 * 5 GHz Wi-Fi unlock research (ILCE-6700 FW 2.00 offsets and unlock model):
 *   - https://github.com/Mehanna98/Project-Wildcard-a6700   (GPL-3.0)
 *       src/a6700_og_menu_ram.c, the offset source and the on-device validation
 *
 * Pure helpers shared by the module and the host unit test.
 *
 * Two things live here, and neither one touches a camera:
 *
 *   1. A /proc/self/maps parser that keeps the file offset and the mapped
 *      path. The SDK's pilot_ap_load_maps() deliberately drops both, because
 *      every offset it serves is a link-time VA relative to a load base. This
 *      module's patch sites are *file* offsets inside two libraries the SDK
 *      does not even name, so the translation has to be done here.
 *
 *   2. FIPS 180-4 SHA-256, used to prove the two libraries on disk are the
 *      exact images the offsets were derived from. The SDK ships no hash, and
 *      borrowing one from libc is not an option on this body.
 *
 * Both are compiled into the host test verbatim (the test includes this .c),
 * so what the test exercises is what ships.
 */
#ifndef PILOT_WIFI5G_COMMON_H
#define PILOT_WIFI5G_COMMON_H

#include <stddef.h>
#include <stdint.h>

/* ---- /proc/self/maps ---------------------------------------------------- */

/* Sized from a real dump rather than guessed: a cold boot with all modules
 * loaded produced 859+ /proc/self/maps lines, of which 512 were parsed and the
 * rest silently dropped, taking libWlanResource.so with them. The table must
 * cover every line, not just the ones we expect, so 2048 leaves room for the
 * ~2x growth a few more modules or a tethering session would add.
 *
 * The cost is BSS, not stack: the maps table is far too large to put in a
 * frame, because the callers run on the module worker and on the PM resume
 * callback, and neither is guaranteed a large stack. */
#define WIFI5G_MAPS_MAX 2048u
#define WIFI5G_PATH_MAX 192u

/* prot bits, matching pilot_ap_hook.h */
#define WIFI5G_PROT_R 1u
#define WIFI5G_PROT_W 2u
#define WIFI5G_PROT_X 4u

typedef struct Wifi5gMapEntry {
    uint64_t lo;
    uint64_t hi;
    uint64_t file_off; /* the 4th column: offset into the mapped file */
    uint8_t  prot;
    char     path[WIFI5G_PATH_MAX]; /* empty when the mapping is anonymous */
} Wifi5gMapEntry;

typedef struct Wifi5gMaps {
    Wifi5gMapEntry entries[WIFI5G_MAPS_MAX];
    uint32_t       count;
} Wifi5gMaps;

/* Parse a /proc/self/maps text buffer.
 *
 * Returns the number of entries stored, or 0 when the input yields nothing
 * usable. Malformed lines are skipped rather than aborting the parse: a maps
 * file legitimately contains lines this parser does not care about, and one bad
 * line must not hide the entry we are looking for.
 *
 * Lines are split on '\n'; a trailing '\r' is tolerated so a buffer captured
 * on another host still parses. */
uint32_t wifi5g_maps_parse(const char *text, size_t len, Wifi5gMaps *out);

/* True when `path` ends with `suffix`.
 *
 * The suffix carries its leading '/' on purpose: matching "libWlanResource.so"
 * as a bare substring would also accept a hypothetical
 * "libWlanResource.so.bak" or "old_libWlanResource.so", and the whole point of
 * the guard is to pin the exact image. */
int wifi5g_path_ends_with(const char *path, const char *suffix);

/* Translate a file offset inside the mapping whose path ends with `suffix`
 * into a runtime virtual address.
 *
 * `req_prot` is a mask the mapping must satisfy. `len` bytes starting at
 * `file_off` must lie entirely inside a single mapping, so the caller can never
 * be handed an address that straddles two segments and would write half of a
 * patch into a different page than it verified.
 *
 * Returns 0 when no mapping matches. `out_prot` and `out_path` are optional. */
uint64_t wifi5g_maps_find(const Wifi5gMaps *maps,
                          const char *suffix,
                          uint64_t file_off,
                          uint64_t len,
                          uint8_t req_prot,
                          uint8_t *out_prot,
                          char *out_path,
                          size_t path_cap);

/* Look up the mapping that contains `addr` and report its permissions.
 * Returns 1 when found. */
int wifi5g_maps_addr_prot(const Wifi5gMaps *maps, uint64_t addr, uint8_t *out_prot);

/* ---- SHA-256 ------------------------------------------------------------ */

typedef struct Wifi5gSha256 {
    uint32_t h[8];
    uint8_t  block[64];
    uint64_t len;   /* total bytes fed */
    uint32_t fill;  /* bytes currently in block */
} Wifi5gSha256;

void wifi5g_sha256_init(Wifi5gSha256 *ctx);
void wifi5g_sha256_update(Wifi5gSha256 *ctx, const void *data, size_t len);
void wifi5g_sha256_final(Wifi5gSha256 *ctx, uint8_t digest[32]);

/* One-shot convenience wrapper. */
void wifi5g_sha256(const void *data, size_t len, uint8_t digest[32]);

#endif /* PILOT_WIFI5G_COMMON_H */
