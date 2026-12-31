/* SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot | Research: https://github.com/Himpq/FireHydrant */
#pragma once
#include "pilot.h"
#include <string.h>
static const uint32_t ADC_ADDR = 0x220dc0u;
/* selector immediates: two CP code sites choosing the table row */
static const uint32_t SEL_ADDR[2] = {0x457314u, 0x4aaa9cu};
static const unsigned char SEL_STOCK[8] = {0x4f,0xf4,0x21,0x45, 0x4f,0xf4,0x21,0x46};
static const unsigned char SEL_A000[8]  = {0x4f,0xf4,0x20,0x45, 0x4f,0xf4,0x20,0x46};

static const unsigned char guard[32] = {
    1,0xa0,0,0, 2,0xa0,0,0, 1,0xa1,0,0, 2,0xa1,0,0,
    0xf0,0xb5,3,0xaf,0x2d,0xe9,0,7,5,0x46,0x0c,0x46,0xe9,0x6d,0x8e,0x68
};
static const unsigned char suffix[20] = {
    8,0x68,0x31,0x88,0x6f,0xf2,0x8c,0xf4,0x40,0xf2,
    0x6e,0x18,0,0x28,0xe0,0x60,0xc0,0xf2,0xa3,0x28
};

/* byte layout matches cpapp-b-stock.bin offset 0x118dc0 (tail 70 47 00 bf). */
static int decode(const unsigned char *data)
{
    if (!data) return -2;
    if (data[0] != 0x70 || data[1] != 0x47 || data[2] != 0 || data[3] != 0xbf ||
        memcmp(data + 12, guard, sizeof guard) ||
        memcmp(data + 44, suffix, sizeof suffix)) return -3;
    for (unsigned i = 4; i <= 8; i += 4)
        if (data[i] || data[i + 2] || data[i + 3] ||
            (data[i + 1] != 0xa0 && data[i + 1] != 0xa1)) return -4;
    return (data[5] == 0xa1) * 2 + (data[9] == 0xa1);
}


/* stable read: two matching transfers of the whole line */
static int adc_stable_read(const PilotCpMemApi *cp, uint32_t addr, unsigned char *out, unsigned len)
{
    unsigned char again[64];
    if (!cp || !cp->read || len > sizeof again) return -1;
    if (cp->read(addr, out, len) != PILOT_STATUS_OK) return -1;
    if (cp->read(addr, again, len) != PILOT_STATUS_OK) return -1;
    return memcmp(out, again, len) == 0 ? 0 : -1;
}

/* Check both selectors before either write. The normal RAW path owns only
 * selectors, never the experimental matrix. */
static int adc_selector_snapshot(const PilotCpMemApi *cp)
{
    unsigned char line[8], table[64];
    if (adc_stable_read(cp,ADC_ADDR,table,64)) return -1;
    if (decode(table)!=1) return -2;
    for (unsigned i=0;i<2;i++)
        if (adc_stable_read(cp,SEL_ADDR[i],line+i*4,4)) return -1;
    if (!memcmp(line,SEL_STOCK,8)) return 3;
    if (!memcmp(line,SEL_A000,8)) return 4;
    return -2;
}
