/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot
 *
 * 5 GHz Wi-Fi unlock research (ILCE-6700 FW 2.00 offsets and unlock model):
 *   - https://github.com/Mehanna98/Project-Wildcard-a6700   (GPL-3.0)
 *       src/a6700_og_menu_ram.c — offset source, stock bytes, and the
 *       on-device validation of the whole three-site toggle
 *
 * AUTO-GENERATED from the upstream specification by hand transcription.
 * Every constant here is round-trip verified against the source file above,
 * and the host unit test re-checks the byte patterns.
 *
 * Unlike cine_ei, this feature IS battery-pull safe: every site is a RAM-only
 * rewrite of a library that is re-mapped from disk on the next boot, and the
 * module never writes flash.
 */
#ifndef PILOT_WIFI5G_OFFSETS_H
#define PILOT_WIFI5G_OFFSETS_H

#include <stdint.h>

/* ---- Site 1: libWlanResource.so ----------------------------------------- *
 *
 * Overrides the region lookup so the body accepts the "XR/77" region table
 * (2.4 GHz ch 1..13 plus 5 GHz ch 36..140 and 149..165) instead of the
 * 2.4 GHz-only table a CN1 body is locked to.
 *
 * Stock:  6d ee ff 97 60 08 f8 37   (bl <Backup_read(0x00A5000B)>)
 * Patched: 63 00 80 52 a3 3f 01 39  (mov w3, #3 ; str w3, [x29, #0x7C])
 *         i.e. the region argument is forced to 3 and stored into the frame
 *         slot the lookup result is read from. */
#define WIFI5G_WLAN_SONAME   "/libWlanResource.so"
#define WIFI5G_WLAN_SONAME_LEN 19u
#define WIFI5G_WLAN_SIZE     43864ULL
#define WIFI5G_WLAN_OFF      0x0000758CULL
#define WIFI5G_WLAN_LEN      8ULL

static const uint8_t k_wifi5g_wlan_stock[8] = {
    0x6d, 0xee, 0xff, 0x97, 0x60, 0x08, 0xf8, 0x37
};
static const uint8_t k_wifi5g_wlan_new[8] = {
    0x63, 0x00, 0x80, 0x52, 0xa3, 0x3f, 0x01, 0x39
};

/* SHA-256 of the exact on-disk libWlanResource.so the offset was derived
 * from. A different image means the offset is meaningless, so the module
 * refuses to touch it rather than writing eight bytes at a guessed address. */
static const uint8_t k_wifi5g_wlan_sha256[32] = {
    0x3c, 0x43, 0x41, 0xaa, 0x82, 0x44, 0x5d, 0xee,
    0x8d, 0x5e, 0xdc, 0x27, 0xc7, 0x60, 0xe9, 0x15,
    0xd7, 0x87, 0xcd, 0xfe, 0x9f, 0x98, 0xaa, 0xfa,
    0xf5, 0x36, 0xd7, 0xc1, 0xa2, 0x80, 0x08, 0xae
};

/* ---- Site 2: libNetService.so ------------------------------------------- *
 *
 * isValidWifi5GHz() is turned into an unconditional "yes".
 *
 * Stock:  fd 7b b8 a9 c1 01 00 90   (adrp x29, ... / ldr ... — the real body)
 * Patched: 20 00 80 52 c0 03 5f d6  (mov w0, #1 ; ret) */
#define WIFI5G_NETS_SONAME   "/libNetService.so"
#define WIFI5G_NETS_SONAME_LEN 17u
#define WIFI5G_NETS_SIZE     946776ULL
#define WIFI5G_NETS_OFF      0x0007B118ULL
#define WIFI5G_NETS_LEN      8ULL

static const uint8_t k_wifi5g_nets_stock[8] = {
    0xfd, 0x7b, 0xb8, 0xa9, 0xc1, 0x01, 0x00, 0x90
};
static const uint8_t k_wifi5g_nets_new[8] = {
    0x20, 0x00, 0x80, 0x52, 0xc0, 0x03, 0x5f, 0xd6
};

static const uint8_t k_wifi5g_nets_sha256[32] = {
    0x4c, 0xd3, 0x95, 0x21, 0x03, 0xa6, 0x1a, 0xc4,
    0xb4, 0x1e, 0x61, 0xc8, 0x4a, 0x30, 0xa5, 0x40,
    0xa3, 0xf7, 0xfc, 0xfb, 0x7e, 0x0a, 0x57, 0x01,
    0x33, 0x9b, 0xf9, 0xe7, 0x52, 0x32, 0xf1, 0xfa
};

/* ---- Site 3: appFw.so .bss ---------------------------------------------- *
 *
 * wi_fi_frequency_band_dst is a pair of u32 in .bss. Writing 1 to both makes
 * Network > Wi-Fi > Wi-Fi Frequency Band appear without a reboot; the module
 * restores the value it found on disable.
 *
 * These are link-time VAs relative to the appFw.so load base, not file
 * offsets — appFw's LOAD #3 carries a +0x20000 delta, which is why this site
 * is expressed differently from the two library sites above.
 *
 * The stock value is NOT a constant: it is whatever the body holds at the
 * moment the module first reads it (0 on a 2.4 GHz-locked body). Only the
 * "both words agree and are in range" shape is fixed, and that is what the
 * guard checks. */
#define WIFI5G_BAND_VA1  0x08D7EB00ULL
#define WIFI5G_BAND_VA2  0x08D7EB04ULL
#define WIFI5G_BAND_ON   1u
#define WIFI5G_BAND_MAX  2u

#endif /* PILOT_WIFI5G_OFFSETS_H */
