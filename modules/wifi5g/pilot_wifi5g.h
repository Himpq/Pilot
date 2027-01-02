/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot
 *
 * 5 GHz Wi-Fi unlock for the ILCE-6700 (firmware 2.00).
 *
 * Public surface of the patch engine. Every function here is either read-only
 * or an all-or-nothing toggle, and the host unit test drives all of them
 * through a fake address space, so the rollback and the guards are exercised
 * rather than assumed.
 */
#ifndef PILOT_WIFI5G_H
#define PILOT_WIFI5G_H

#include <stddef.h>
#include <stdint.h>

#include "pilot.h"
#include "pilot_wifi5g_offsets.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    PILOT_WIFI5G_STATE_UNAVAILABLE = 0, /* libraries not mapped, or the image is not the expected one */
    PILOT_WIFI5G_STATE_STOCK       = 1, /* every site stock                                      */
    PILOT_WIFI5G_STATE_APPLIED     = 2, /* every site patched by this module                     */
    PILOT_WIFI5G_STATE_PARTIAL     = 3, /* some sites patched, some stock: a torn state          */
    PILOT_WIFI5G_STATE_CONFLICT    = 4  /* foreign bytes at a site: refuse to touch              */
} PilotWifi5gState;

/* Why a probe or a toggle failed. Kept as a short token so it can go straight
 * into a log line without formatting. */
typedef enum {
    PILOT_WIFI5G_WHY_NONE = 0,
    PILOT_WIFI5G_WHY_MAPS_UNREADABLE,
    PILOT_WIFI5G_WHY_WLAN_NOT_MAPPED,
    PILOT_WIFI5G_WHY_NETS_NOT_MAPPED,
    PILOT_WIFI5G_WHY_APPFW_NOT_MAPPED,
    PILOT_WIFI5G_WHY_WLAN_DISK_OPEN,
    PILOT_WIFI5G_WHY_WLAN_DISK_SIZE,
    PILOT_WIFI5G_WHY_WLAN_DISK_HASH,
    PILOT_WIFI5G_WHY_NETS_DISK_OPEN,
    PILOT_WIFI5G_WHY_NETS_DISK_SIZE,
    PILOT_WIFI5G_WHY_NETS_DISK_HASH,
    PILOT_WIFI5G_WHY_WLAN_FOREIGN,
    PILOT_WIFI5G_WHY_NETS_FOREIGN,
    PILOT_WIFI5G_WHY_BAND_UNMAPPED,
    PILOT_WIFI5G_WHY_BAND_NOT_WRITABLE,
    PILOT_WIFI5G_WHY_BAND_MISMATCH,
    PILOT_WIFI5G_WHY_BAND_RANGE,
    PILOT_WIFI5G_WHY_TORN,
    PILOT_WIFI5G_WHY_WRITE_FAILED,
    PILOT_WIFI5G_WHY_ROLLBACK_FAILED
} PilotWifi5gWhy;

const char *wifi5g_why_name(PilotWifi5gWhy why);
const char *wifi5g_state_name(PilotWifi5gState state);

/* True when `why` means "the body may well support this, it just is not ready
 * yet" rather than "this body cannot do it".
 *
 * libWlanResource.so and libNetService.so are only mapped once Wi-Fi has been
 * switched on — pilot_sdb.c dlopen()s the first one to bring the radio up, and
 * the camera does the same when the user turns Wi-Fi Connect on. A probe that
 * runs before that finds no mapping and must say "not yet", not "unsupported".
 * Treating the two the same is what made this module permanently refuse a
 * perfectly capable body: it probed at boot with Wi-Fi off, concluded the body
 * was unsupported, cleared the saved setting and never looked again.
 *
 * A caller seeing 1 should keep the user's choice and retry later; a caller
 * seeing 0 may conclude the body is not supported. */
int wifi5g_why_is_transient(PilotWifi5gWhy why);

/* ---- Host-test seam ----------------------------------------------------- *
 *
 * The engine reaches the camera through exactly five operations. On a real
 * body these are implemented in pilot_wifi5g_tool.c against libc; the host
 * test substitutes a sparse fake address space. Anything that changes the
 * real implementations must be mirrored in tests/test_wifi5g.c. */
typedef struct PilotWifi5gHal {
    /* Read /proc/self/maps into `buf`. Returns the byte count, 0 on failure. */
    size_t   (*read_maps)(char *buf, size_t cap);
    /* Open a file on the camera's filesystem and stream it through `sink`.
     * Returns 1 on success. Used only for the SHA-256 guard. */
    int      (*hash_file)(const char *path, uint64_t *size_out, uint8_t digest[32]);
    /* Read `len` bytes at `va` into `dst`. Returns 1 on success. */
    int      (*read_va)(uint64_t va, void *dst, size_t len);
    /* Write `len` bytes at `va`, making the pages writable first and restoring
     * their original protection afterwards. Returns 1 when the bytes read back
     * identical. `is_code` selects an icache flush. */
    int      (*write_va)(uint64_t va, const void *src, size_t len, int is_code);
    /* Write a u32 atomically. Used for the two .bss band words. */
    int      (*write_u32)(uint64_t va, uint32_t value);
    void    *ctx;
} PilotWifi5gHal;

/* Bind the real camera implementations. Called once by the module entry. */
void wifi5g_hal_bind_camera(PilotWifi5gHal *hal);

/* Forget the cached disk-image verification and the recorded .bss stock value.
 *
 * Only the host test needs this: on a body /usr/lib is read-only and the
 * module is the only writer in the process, so the cache can never go stale
 * there. The test reuses one fake filesystem across cases. */
void wifi5g_reset_cache(void);

/* ---- Probe / apply / revert --------------------------------------------- */

/* Inspect every site without writing anything.
 *
 * `detail` receives a short diagnostic token meant for the log. `why` is set
 * to the first reason the probe failed, or PILOT_WIFI5G_WHY_NONE.
 *
 * A probe that returns PILOT_WIFI5G_STATE_UNAVAILABLE has not learned enough
 * to say anything about the body, and `band_stock` is not valid in that case. */
PilotWifi5gState wifi5g_status(const PilotWifi5gHal *hal,
                               char *detail,
                               size_t detail_cap,
                               PilotWifi5gWhy *why);

/* All-or-nothing unlock.
 *
 * Returns 1 on success, including the case where the patch was already fully
 * applied. On any failure every byte written so far is rolled back and the
 * body is left exactly as it was found; `why` then says what went wrong. */
int wifi5g_apply(const PilotWifi5gHal *hal, char *detail, size_t detail_cap,
                 PilotWifi5gWhy *why);

/* Restore every byte this module wrote. Returns 1 when the RAM side is stock.
 *
 * Battery-pull safe: the two library sites are re-mapped from disk on the next
 * boot, and the .bss band words are re-initialised by the firmware, so nothing
 * here has to survive a power loss to leave the body clean. */
int wifi5g_revert(const PilotWifi5gHal *hal, char *detail, size_t detail_cap,
                  PilotWifi5gWhy *why);

/* Read the band words the body currently holds. Returns 1 on success. */
int wifi5g_read_band(const PilotWifi5gHal *hal, uint32_t out[2]);

#ifdef __cplusplus
}
#endif

#endif /* PILOT_WIFI5G_H */
