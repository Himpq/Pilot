/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot
 *
 * 5 GHz Wi-Fi unlock for the ILCE-6700 (firmware 2.00).
 *
 * The patch engine. Every camera interaction goes through the PilotWifi5gHal
 * seam, so this file has no libc include beyond <string.h> and links straight
 * into the host unit test.
 *
 * Three sites, written in this order and verified before the first byte:
 *
 *   1. libWlanResource.so @ file 0x0758C, 8 bytes of R-X code. Replaces the
 *      region lookup so the body accepts the XR/77 table (2.4 GHz ch 1..13
 *      plus 5 GHz ch 36..140 and 149..165).
 *   2. libNetService.so @ file 0x7B118, 8 bytes of R-X code. Turns
 *      isValidWifi5GHz() into `mov w0, #1; ret`.
 *   3. appFw.so .bss 0x08D7EB00 / 0x08D7EB04, two u32. Writing 1 to both makes
 *      Network > Wi-Fi > Wi-Fi Frequency Band appear without a reboot.
 *
 * Site 3 is written LAST on purpose: it is what makes the menu entry visible,
 * and the entry must not be reachable before the region table and the
 * validity check actually accept 5 GHz.
 *
 * ---------------------------------------------------------------------------
 * Battery-pull safe
 * ---------------------------------------------------------------------------
 * Nothing is written to flash. The two library sites live in mappings that are
 * re-created from disk on the next boot, and the .bss words are re-initialised
 * by the firmware. A battery pull therefore leaves the body stock with no
 * residue, which is the opposite of cine_ei.
 *
 * ---------------------------------------------------------------------------
 * The .bss stock value is not a constant
 * ---------------------------------------------------------------------------
 * The band words hold whatever the body had at boot (0 on a 2.4 GHz-locked
 * body). The module records that value the first time it probes a stock body
 * and writes it back on revert.
 *
 * If the probe instead finds the code sites already patched, the original band
 * value is unknowable — reading it now would record our own 1 as "stock", and
 * revert would then leave the menu entry visible forever. In that case the band
 * is left alone and the log says so. It is harmless: the next boot
 * re-initialises it from the firmware's own region setting.
 */

#define _GNU_SOURCE
#include "pilot_wifi5g.h"
#include "pilot_wifi5g_common.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>

/* Large enough for a full /proc/self/maps on this body.
 *
 * Sized from a real dump, not guessed: a cold boot with all modules loaded
 * produced 859+ lines and 64 KB was not enough — the read filled the buffer
 * exactly, so every mapping past that point was silently invisible. 256 KB
 * leaves room for the ~2x growth a tethering session adds. */
#define WIFI5G_MAPS_BUF 262144u

/* Read chunk for the disk hash. Matches a page, which is the size the camera's
 * page cache hands back anyway. */
#define WIFI5G_HASH_CHUNK 4096u

static const PilotWifi5gHal *g_hal;

/* Serialises every engine entry point.
 *
 * Two threads reach these functions: the module worker, and the PM resume
 * callback (which re-applies after a suspend). They both need the scratch
 * buffers below, which are static because a 256 KB text buffer plus a 458 KB
 * entry table cannot live in a frame on either of those stacks.
 *
 * The lock is not only about the buffers: the maps table is read once and then
 * used to resolve addresses that get written, so two interleaved runs could
 * each resolve against a table the other has already invalidated. Holding one
 * lock across resolve-verify-write makes the whole transition atomic with
 * respect to the other thread.
 *
 * The host test calls these from one thread and never contends, so this is
 * uncontended there; the lock is a plain mutex with no priority or error
 * checking, matching the rest of the module. */
static pthread_mutex_t g_engine_lock = PTHREAD_MUTEX_INITIALIZER;

/* Scratch for one maps read. Static for the reason above: these are far too
 * large for the worker or PM callback stack. Never used outside g_engine_lock. */
static char       g_maps_buf[WIFI5G_MAPS_BUF];
static Wifi5gMaps g_maps;

/* Disk-image verification result, cached for the life of the process.
 *
 * /usr/lib is read-only and the module is the only writer in this process, so
 * a library that hashed correctly once cannot change underneath us. Re-hashing
 * 946 KB on every menu callback would burn the very power this feature is
 * meant to save. The host test resets it between cases. */
static int g_wlan_verified;
static int g_nets_verified;

/* The .bss band value this module found on a stock body, and whether it was
 * ever observed. See the note at the top of the file. */
static uint32_t g_band_stock;
static int      g_band_stock_known;

void wifi5g_hal_bind_camera(PilotWifi5gHal *hal)
{
    g_hal = hal;
}

void wifi5g_reset_cache(void)
{
    g_wlan_verified = 0;
    g_nets_verified = 0;
    g_band_stock = 0;
    g_band_stock_known = 0;
}

const char *wifi5g_why_name(PilotWifi5gWhy why)
{
    switch (why) {
    case PILOT_WIFI5G_WHY_NONE:             return "none";
    case PILOT_WIFI5G_WHY_MAPS_UNREADABLE:  return "maps_unreadable";
    case PILOT_WIFI5G_WHY_WLAN_NOT_MAPPED:  return "wlan_not_mapped";
    case PILOT_WIFI5G_WHY_NETS_NOT_MAPPED:  return "nets_not_mapped";
    case PILOT_WIFI5G_WHY_APPFW_NOT_MAPPED: return "appfw_not_mapped";
    case PILOT_WIFI5G_WHY_WLAN_DISK_OPEN:   return "wlan_disk_open";
    case PILOT_WIFI5G_WHY_WLAN_DISK_SIZE:   return "wlan_disk_size";
    case PILOT_WIFI5G_WHY_WLAN_DISK_HASH:   return "wlan_disk_hash";
    case PILOT_WIFI5G_WHY_NETS_DISK_OPEN:   return "nets_disk_open";
    case PILOT_WIFI5G_WHY_NETS_DISK_SIZE:   return "nets_disk_size";
    case PILOT_WIFI5G_WHY_NETS_DISK_HASH:   return "nets_disk_hash";
    case PILOT_WIFI5G_WHY_WLAN_FOREIGN:     return "wlan_foreign_bytes";
    case PILOT_WIFI5G_WHY_NETS_FOREIGN:     return "nets_foreign_bytes";
    case PILOT_WIFI5G_WHY_BAND_UNMAPPED:    return "band_unmapped";
    case PILOT_WIFI5G_WHY_BAND_NOT_WRITABLE:return "band_not_writable";
    case PILOT_WIFI5G_WHY_BAND_MISMATCH:    return "band_words_differ";
    case PILOT_WIFI5G_WHY_BAND_RANGE:       return "band_out_of_range";
    case PILOT_WIFI5G_WHY_TORN:             return "torn_state";
    case PILOT_WIFI5G_WHY_WRITE_FAILED:     return "write_failed";
    case PILOT_WIFI5G_WHY_ROLLBACK_FAILED:  return "rollback_failed";
    default:                                return "unknown";
    }
}

const char *wifi5g_state_name(PilotWifi5gState state)
{
    switch (state) {
    case PILOT_WIFI5G_STATE_UNAVAILABLE: return "unavailable";
    case PILOT_WIFI5G_STATE_STOCK:       return "stock";
    case PILOT_WIFI5G_STATE_APPLIED:     return "applied";
    case PILOT_WIFI5G_STATE_PARTIAL:     return "partial";
    case PILOT_WIFI5G_STATE_CONFLICT:    return "conflict";
    default:                             return "unknown";
    }
}

int wifi5g_why_is_transient(PilotWifi5gWhy why)
{
    switch (why) {
    /* The radio stack is not up yet, so its libraries are not mapped. This is
     * the normal state of a camera that boots with Wi-Fi off, and it resolves
     * itself the moment Wi-Fi Connect is switched on. */
    case PILOT_WIFI5G_WHY_WLAN_NOT_MAPPED:
    case PILOT_WIFI5G_WHY_NETS_NOT_MAPPED:
    /* appFw.so is mapped at boot by the AP loader, but a probe that runs very
     * early can still miss it, and the worker retries. */
    case PILOT_WIFI5G_WHY_APPFW_NOT_MAPPED:
    case PILOT_WIFI5G_WHY_MAPS_UNREADABLE:
        return 1;
    /* Everything else is a real statement about the body: a foreign byte at a
     * site, an image that is not this firmware, a band pair that disagrees.
     * Retrying will not change any of them. */
    default:
        return 0;
    }
}

/* ---- Internals ---------------------------------------------------------- */

static int bytes_are(const uint8_t *cur, const uint8_t *want, size_t len)
{
    return memcmp(cur, want, len) == 0;
}

/* Read one of the two library sites and classify it.
 *
 * Returns PILOT_WIFI5G_STATE_STOCK / _APPLIED, or _CONFLICT when the bytes are
 * neither — which means something else wrote there and the module must not
 * guess. `want` and `alt` are the two legal contents for the requested
 * direction, so a call with want=new/alt=stock accepts an already-applied site
 * as well as a stock one. */
static PilotWifi5gState classify_site(const PilotWifi5gHal *hal,
                                      uint64_t va,
                                      const uint8_t *stock,
                                      const uint8_t *patched,
                                      size_t len,
                                      uint8_t *cur_out)
{
    uint8_t cur[16];

    if (len > sizeof(cur))
        return PILOT_WIFI5G_STATE_CONFLICT;
    if (!hal->read_va(va, cur, len))
        return PILOT_WIFI5G_STATE_UNAVAILABLE;
    if (cur_out)
        memcpy(cur_out, cur, len);
    if (bytes_are(cur, stock, len))
        return PILOT_WIFI5G_STATE_STOCK;
    if (bytes_are(cur, patched, len))
        return PILOT_WIFI5G_STATE_APPLIED;
    return PILOT_WIFI5G_STATE_CONFLICT;
}

/* Prove the on-disk image is the one the offsets were derived from.
 *
 * A size mismatch and a hash mismatch are reported separately: the first means
 * a different firmware build, the second means a same-sized but different
 * image, and the log is the only place anyone will ever tell them apart. */
static int verify_disk_image(const PilotWifi5gHal *hal,
                             const char *path,
                             uint64_t want_size,
                             const uint8_t want_sha[32],
                             PilotWifi5gWhy why_open,
                             PilotWifi5gWhy why_size,
                             PilotWifi5gWhy why_hash,
                             PilotWifi5gWhy *why)
{
    uint64_t size = 0;
    uint8_t digest[32];

    if (!path || !path[0]) {
        *why = why_open;
        return 0;
    }
    if (!hal->hash_file(path, &size, digest)) {
        *why = why_open;
        return 0;
    }
    if (size != want_size) {
        *why = why_size;
        return 0;
    }
    if (memcmp(digest, want_sha, 32u) != 0) {
        *why = why_hash;
        return 0;
    }
    return 1;
}

/* Everything the engine learned about the body in one pass.
 *
 * Held in a struct rather than passed around as eight out-params because both
 * the probe and the toggle need the same picture, and because the toggle's
 * rollback needs the addresses it resolved during verification. */
typedef struct Wifi5gSites {
    uint64_t wlan_va;
    uint64_t nets_va;
    uint64_t band_va1;
    uint64_t band_va2;
    uint8_t  wlan_cur[8];
    uint8_t  nets_cur[8];
    uint32_t band_cur[2];
    int      wlan_is_stock;
    int      wlan_is_new;
    int      nets_is_stock;
    int      nets_is_new;
    int      band_mapped;   /* both words sit in a writable mapping */
    int      band_usable;   /* mapped AND the pair agrees AND is in range */
} Wifi5gSites;

/* Resolve and verify every site without writing.
 *
 * `maps` is the already-parsed maps buffer; the caller owns it because it is
 * 64 KB and has no business on this function's stack. */
static PilotWifi5gState resolve_sites(const PilotWifi5gHal *hal,
                                      const Wifi5gMaps *maps,
                                      Wifi5gSites *out,
                                      PilotWifi5gWhy *why)
{
    char path[WIFI5G_PATH_MAX];
    uint8_t prot = 0;
    uint64_t va;
    PilotWifi5gState s1, s2;

    memset(out, 0, sizeof(*out));

    /* ---- Site 1: libWlanResource.so ---- */
    va = wifi5g_maps_find(maps, WIFI5G_WLAN_SONAME, WIFI5G_WLAN_OFF,
                          WIFI5G_WLAN_LEN, WIFI5G_PROT_R | WIFI5G_PROT_X,
                          &prot, path, sizeof(path));
    if (!va) {
        *why = PILOT_WIFI5G_WHY_WLAN_NOT_MAPPED;
        return PILOT_WIFI5G_STATE_UNAVAILABLE;
    }
    out->wlan_va = va;

    if (!g_wlan_verified) {
        if (!verify_disk_image(hal, path, WIFI5G_WLAN_SIZE, k_wifi5g_wlan_sha256,
                               PILOT_WIFI5G_WHY_WLAN_DISK_OPEN,
                               PILOT_WIFI5G_WHY_WLAN_DISK_SIZE,
                               PILOT_WIFI5G_WHY_WLAN_DISK_HASH, why))
            return PILOT_WIFI5G_STATE_UNAVAILABLE;
        g_wlan_verified = 1;
    }

    s1 = classify_site(hal, va, k_wifi5g_wlan_stock, k_wifi5g_wlan_new,
                       WIFI5G_WLAN_LEN, out->wlan_cur);
    if (s1 == PILOT_WIFI5G_STATE_UNAVAILABLE) {
        *why = PILOT_WIFI5G_WHY_WLAN_NOT_MAPPED;
        return PILOT_WIFI5G_STATE_UNAVAILABLE;
    }
    if (s1 == PILOT_WIFI5G_STATE_CONFLICT) {
        *why = PILOT_WIFI5G_WHY_WLAN_FOREIGN;
        return PILOT_WIFI5G_STATE_CONFLICT;
    }
    out->wlan_is_stock = (s1 == PILOT_WIFI5G_STATE_STOCK);
    out->wlan_is_new   = (s1 == PILOT_WIFI5G_STATE_APPLIED);

    /* ---- Site 2: libNetService.so ---- */
    va = wifi5g_maps_find(maps, WIFI5G_NETS_SONAME, WIFI5G_NETS_OFF,
                          WIFI5G_NETS_LEN, WIFI5G_PROT_R | WIFI5G_PROT_X,
                          &prot, path, sizeof(path));
    if (!va) {
        *why = PILOT_WIFI5G_WHY_NETS_NOT_MAPPED;
        return PILOT_WIFI5G_STATE_UNAVAILABLE;
    }
    out->nets_va = va;

    if (!g_nets_verified) {
        if (!verify_disk_image(hal, path, WIFI5G_NETS_SIZE, k_wifi5g_nets_sha256,
                               PILOT_WIFI5G_WHY_NETS_DISK_OPEN,
                               PILOT_WIFI5G_WHY_NETS_DISK_SIZE,
                               PILOT_WIFI5G_WHY_NETS_DISK_HASH, why))
            return PILOT_WIFI5G_STATE_UNAVAILABLE;
        g_nets_verified = 1;
    }

    s2 = classify_site(hal, va, k_wifi5g_nets_stock, k_wifi5g_nets_new,
                       WIFI5G_NETS_LEN, out->nets_cur);
    if (s2 == PILOT_WIFI5G_STATE_UNAVAILABLE) {
        *why = PILOT_WIFI5G_WHY_NETS_NOT_MAPPED;
        return PILOT_WIFI5G_STATE_UNAVAILABLE;
    }
    if (s2 == PILOT_WIFI5G_STATE_CONFLICT) {
        *why = PILOT_WIFI5G_WHY_NETS_FOREIGN;
        return PILOT_WIFI5G_STATE_CONFLICT;
    }
    out->nets_is_stock = (s2 == PILOT_WIFI5G_STATE_STOCK);
    out->nets_is_new   = (s2 == PILOT_WIFI5G_STATE_APPLIED);

    /* ---- Site 3: appFw.so .bss band words ----
     *
     * These are link-time VAs relative to the appFw.so load base, so the base
     * is needed rather than a file offset. A missing base is reported as
     * unavailable, not as a failure: without it the frequency-band menu simply
     * cannot be made to appear, and the code sites alone would be a half
     * feature. The caller decides whether that is acceptable. */
    {
        uint64_t base = wifi5g_maps_find(maps, "/appFw.so", 0, 1,
                                         WIFI5G_PROT_R, NULL, NULL, 0);
        if (!base) {
            *why = PILOT_WIFI5G_WHY_APPFW_NOT_MAPPED;
            return PILOT_WIFI5G_STATE_UNAVAILABLE;
        }
        out->band_va1 = base + WIFI5G_BAND_VA1;
        out->band_va2 = base + WIFI5G_BAND_VA2;

        if (!wifi5g_maps_addr_prot(maps, out->band_va1, &prot)) {
            *why = PILOT_WIFI5G_WHY_BAND_UNMAPPED;
            return PILOT_WIFI5G_STATE_UNAVAILABLE;
        }
        if ((prot & (WIFI5G_PROT_R | WIFI5G_PROT_W)) != (WIFI5G_PROT_R | WIFI5G_PROT_W)) {
            *why = PILOT_WIFI5G_WHY_BAND_NOT_WRITABLE;
            return PILOT_WIFI5G_STATE_UNAVAILABLE;
        }
        out->band_mapped = 1;

        if (!hal->read_va(out->band_va1, &out->band_cur[0], 4u) ||
            !hal->read_va(out->band_va2, &out->band_cur[1], 4u)) {
            *why = PILOT_WIFI5G_WHY_BAND_UNMAPPED;
            return PILOT_WIFI5G_STATE_UNAVAILABLE;
        }
        if (out->band_cur[0] != out->band_cur[1]) {
            /* Two words that disagree mean we are not looking at the pair we
             * think we are. Refuse rather than "fix" half of it. */
            *why = PILOT_WIFI5G_WHY_BAND_MISMATCH;
            return PILOT_WIFI5G_STATE_UNAVAILABLE;
        }
        if (out->band_cur[0] > WIFI5G_BAND_MAX) {
            *why = PILOT_WIFI5G_WHY_BAND_RANGE;
            return PILOT_WIFI5G_STATE_UNAVAILABLE;
        }
        out->band_usable = 1;
    }

    *why = PILOT_WIFI5G_WHY_NONE;
    if (out->wlan_is_new && out->nets_is_new)
        return PILOT_WIFI5G_STATE_APPLIED;
    if (out->wlan_is_stock && out->nets_is_stock)
        return PILOT_WIFI5G_STATE_STOCK;
    return PILOT_WIFI5G_STATE_PARTIAL;
}

/* Record the stock band value, but only from a body whose code sites are
 * stock. Reading it while patched would record our own 1 as "stock". */
static void remember_band_stock(const Wifi5gSites *sites)
{
    if (g_band_stock_known)
        return;
    if (!sites->band_usable)
        return;
    if (!(sites->wlan_is_stock && sites->nets_is_stock))
        return;
    g_band_stock = sites->band_cur[0];
    g_band_stock_known = 1;
}

static int load_maps(const PilotWifi5gHal *hal, char *buf, size_t cap,
                     Wifi5gMaps *maps, PilotWifi5gWhy *why)
{
    size_t got;

    memset(maps, 0, sizeof(*maps));
    got = hal->read_maps(buf, cap);
    if (!got) {
        *why = PILOT_WIFI5G_WHY_MAPS_UNREADABLE;
        return 0;
    }
    if (!wifi5g_maps_parse(buf, got, maps)) {
        *why = PILOT_WIFI5G_WHY_MAPS_UNREADABLE;
        return 0;
    }
    return 1;
}

/* ---- Public API --------------------------------------------------------- */

PilotWifi5gState wifi5g_status(const PilotWifi5gHal *hal,
                               char *detail,
                               size_t detail_cap,
                               PilotWifi5gWhy *why)
{
    Wifi5gSites sites;
    PilotWifi5gWhy local_why = PILOT_WIFI5G_WHY_NONE;
    PilotWifi5gState state;

    if (detail && detail_cap)
        detail[0] = '\0';
    if (!why)
        why = &local_why;
    *why = PILOT_WIFI5G_WHY_NONE;
    if (!hal || !hal->read_maps || !hal->read_va || !hal->hash_file) {
        *why = PILOT_WIFI5G_WHY_MAPS_UNREADABLE;
        return PILOT_WIFI5G_STATE_UNAVAILABLE;
    }

    pthread_mutex_lock(&g_engine_lock);
    if (!load_maps(hal, g_maps_buf, sizeof(g_maps_buf), &g_maps, why)) {
        pthread_mutex_unlock(&g_engine_lock);
        return PILOT_WIFI5G_STATE_UNAVAILABLE;
    }

    state = resolve_sites(hal, &g_maps, &sites, why);
    if (state == PILOT_WIFI5G_STATE_UNAVAILABLE || state == PILOT_WIFI5G_STATE_CONFLICT) {
        pthread_mutex_unlock(&g_engine_lock);
        return state;
    }

    remember_band_stock(&sites);

    if (detail && detail_cap) {
        snprintf(detail, detail_cap,
                 "wlan=%s nets=%s band=%u/%u band_stock=%s",
                 sites.wlan_is_new ? "new" : "stock",
                 sites.nets_is_new ? "new" : "stock",
                 (unsigned)sites.band_cur[0], (unsigned)sites.band_cur[1],
                 g_band_stock_known ? "known" : "unknown");
    }
    pthread_mutex_unlock(&g_engine_lock);
    return state;
}

int wifi5g_read_band(const PilotWifi5gHal *hal, uint32_t out[2])
{
    Wifi5gSites sites;
    PilotWifi5gWhy why = PILOT_WIFI5G_WHY_NONE;
    int ok;

    if (!hal || !hal->read_maps || !hal->read_va || !out)
        return 0;

    pthread_mutex_lock(&g_engine_lock);
    ok = load_maps(hal, g_maps_buf, sizeof(g_maps_buf), &g_maps, &why) &&
         resolve_sites(hal, &g_maps, &sites, &why) != PILOT_WIFI5G_STATE_UNAVAILABLE;
    if (ok) {
        out[0] = sites.band_cur[0];
        out[1] = sites.band_cur[1];
    }
    pthread_mutex_unlock(&g_engine_lock);
    return ok;
}

/* Shared body of apply and revert.
 *
 * `want_new` selects the direction. Everything is verified before the first
 * write, and a failure at any step rolls the earlier writes back in reverse
 * order, so the body is never left in a state the module did not intend. */
static int toggle(const PilotWifi5gHal *hal,
                  int want_new,
                  char *detail,
                  size_t detail_cap,
                  PilotWifi5gWhy *why)
{
    Wifi5gSites sites;
    PilotWifi5gState state;
    const uint8_t *wlan_want, *wlan_alt, *nets_want, *nets_alt;
    int wlan_written = 0, nets_written = 0, band_written = 0;
    int band_written1 = 0, band_written2 = 0;
    int result = 0;
    uint32_t band_want;

    if (detail && detail_cap)
        detail[0] = '\0';
    *why = PILOT_WIFI5G_WHY_NONE;
    if (!hal || !hal->read_maps || !hal->read_va || !hal->write_va ||
        !hal->write_u32 || !hal->hash_file) {
        *why = PILOT_WIFI5G_WHY_MAPS_UNREADABLE;
        return 0;
    }

    /* Held across the whole transition, not just the maps read: the resolved
     * addresses come out of this table, and the PM resume callback can enter
     * the same engine while the worker is halfway through writing. */
    pthread_mutex_lock(&g_engine_lock);

    if (!load_maps(hal, g_maps_buf, sizeof(g_maps_buf), &g_maps, why))
        goto out;

    state = resolve_sites(hal, &g_maps, &sites, why);
    if (state == PILOT_WIFI5G_STATE_UNAVAILABLE || state == PILOT_WIFI5G_STATE_CONFLICT)
        goto out;

    remember_band_stock(&sites);

    wlan_want = want_new ? k_wifi5g_wlan_new : k_wifi5g_wlan_stock;
    wlan_alt  = want_new ? k_wifi5g_wlan_stock : k_wifi5g_wlan_new;
    nets_want = want_new ? k_wifi5g_nets_new : k_wifi5g_nets_stock;
    nets_alt  = want_new ? k_wifi5g_nets_stock : k_wifi5g_nets_new;

    /* ---- Write 1: libWlanResource.so ---- */
    if (!bytes_are(sites.wlan_cur, wlan_want, WIFI5G_WLAN_LEN)) {
        if (!hal->write_va(sites.wlan_va, wlan_want, WIFI5G_WLAN_LEN, 1)) {
            *why = PILOT_WIFI5G_WHY_WRITE_FAILED;
            goto fail;
        }
        wlan_written = 1;
    }

    /* ---- Write 2: libNetService.so ---- */
    if (!bytes_are(sites.nets_cur, nets_want, WIFI5G_NETS_LEN)) {
        if (!hal->write_va(sites.nets_va, nets_want, WIFI5G_NETS_LEN, 1)) {
            *why = PILOT_WIFI5G_WHY_WRITE_FAILED;
            goto fail;
        }
        nets_written = 1;
    }

    /* ---- Write 3: the .bss band pair ----
     *
     * On apply this is the last step, because it is what makes the menu entry
     * visible; the entry must not be reachable before the two code sites
     * actually accept 5 GHz.
     *
     * On revert the band is only restored when the stock value was observed.
     * See the note at the top of the file for why it can be unknown.
     *
     * Each word gets its OWN "written" flag. Setting a single flag only after
     * both writes succeed means a failure on the second word rolls back
     * neither, leaving the body with a torn 1/0 pair — and the probe's
     * "both words must agree" guard would then refuse to touch it ever again,
     * so the module would have permanently wedged itself. */
    if (want_new) {
        band_want = WIFI5G_BAND_ON;
    } else if (g_band_stock_known) {
        band_want = g_band_stock;
    } else {
        band_want = sites.band_cur[0]; /* untouched: nothing to write, nothing to undo */
    }

    if (want_new || g_band_stock_known) {
        if (sites.band_cur[0] != band_want) {
            if (!hal->write_u32(sites.band_va1, band_want)) {
                *why = PILOT_WIFI5G_WHY_WRITE_FAILED;
                goto fail;
            }
            band_written1 = 1;
        }
        if (sites.band_cur[1] != band_want) {
            if (!hal->write_u32(sites.band_va2, band_want)) {
                *why = PILOT_WIFI5G_WHY_WRITE_FAILED;
                goto fail;
            }
            band_written2 = 1;
        }
    }
    band_written = (band_written1 || band_written2) ? 1 : 0;

    /* ---- Read-back verification ----
     *
     * The HAL's write already compares, but a second independent read through
     * the same path the probe uses is what proves the *whole* picture matches,
     * not just the bytes the writer claimed to have stored. */
    {
        uint8_t wlan_rb[8], nets_rb[8];
        uint32_t band_rb[2];

        if (!hal->read_va(sites.wlan_va, wlan_rb, WIFI5G_WLAN_LEN) ||
            !hal->read_va(sites.nets_va, nets_rb, WIFI5G_NETS_LEN) ||
            !hal->read_va(sites.band_va1, &band_rb[0], 4u) ||
            !hal->read_va(sites.band_va2, &band_rb[1], 4u)) {
            *why = PILOT_WIFI5G_WHY_WRITE_FAILED;
            goto fail;
        }
        if (!bytes_are(wlan_rb, wlan_want, WIFI5G_WLAN_LEN) ||
            !bytes_are(nets_rb, nets_want, WIFI5G_NETS_LEN)) {
            *why = PILOT_WIFI5G_WHY_WRITE_FAILED;
            goto fail;
        }
        if (band_written) {
            uint32_t expect = want_new ? WIFI5G_BAND_ON : g_band_stock;
            if (band_rb[0] != expect || band_rb[1] != expect) {
                *why = PILOT_WIFI5G_WHY_WRITE_FAILED;
                goto fail;
            }
        }
    }

    if (detail && detail_cap) {
        snprintf(detail, detail_cap,
                 "wrote=%d%d%d band=%s state=%s",
                 wlan_written, nets_written, band_written,
                 (want_new || g_band_stock_known) ? "ok" : "left_alone",
                 want_new ? "applied" : "stock");
    }
    result = 1;
    goto out;

fail:
    /* Roll back in reverse order. A rollback that itself fails is worse than
     * the original failure, so it is reported distinctly rather than folded
     * into the generic write error.
     *
     * The band pair is undone word by word: whichever word actually changed is
     * put back, and a word that was never written is left alone. Restoring
     * both unconditionally would be wrong too — writing the pre-image into a
     * word that failed to change is harmless here only because the values are
     * identical, but the per-word flags are what make the intent readable. */
    if (band_written1) {
        if (!hal->write_u32(sites.band_va1, sites.band_cur[0]))
            *why = PILOT_WIFI5G_WHY_ROLLBACK_FAILED;
    }
    if (band_written2) {
        if (!hal->write_u32(sites.band_va2, sites.band_cur[1]))
            *why = PILOT_WIFI5G_WHY_ROLLBACK_FAILED;
    }
    if (nets_written) {
        if (!hal->write_va(sites.nets_va, nets_alt, WIFI5G_NETS_LEN, 1))
            *why = PILOT_WIFI5G_WHY_ROLLBACK_FAILED;
    }
    if (wlan_written) {
        if (!hal->write_va(sites.wlan_va, wlan_alt, WIFI5G_WLAN_LEN, 1))
            *why = PILOT_WIFI5G_WHY_ROLLBACK_FAILED;
    }
    if (detail && detail_cap)
        snprintf(detail, detail_cap, "rolled_back why=%s", wifi5g_why_name(*why));
    result = 0;

out:
    pthread_mutex_unlock(&g_engine_lock);
    return result;
}

int wifi5g_apply(const PilotWifi5gHal *hal, char *detail, size_t detail_cap,
                 PilotWifi5gWhy *why)
{
    PilotWifi5gWhy local = PILOT_WIFI5G_WHY_NONE;
    return toggle(hal, 1, detail, detail_cap, why ? why : &local);
}

int wifi5g_revert(const PilotWifi5gHal *hal, char *detail, size_t detail_cap,
                  PilotWifi5gWhy *why)
{
    PilotWifi5gWhy local = PILOT_WIFI5G_WHY_NONE;
    return toggle(hal, 0, detail, detail_cap, why ? why : &local);
}
