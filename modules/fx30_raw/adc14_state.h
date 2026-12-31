/* SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot | Research: https://github.com/Himpq/FireHydrant */
#include <stdint.h>
#include <string.h>
static const uint32_t stock_line[16]={
    0xbf004770,0xa000,0xa100,0xa001,0xa002,0xa101,0xa102,0xaf03b5f0,
    0x0700e92d,0x460c4605,0x688e6de9,0x88316808,0xf48cf26f,0x186ef240,0x60e02800,0x28a3f2c0
};
static const char *adc_state(uint32_t line[16])
{
    unsigned a=line[1],b=line[2];
    if (line[0]!=stock_line[0] || memcmp(line+3,stock_line+3,52)) return "Unknown table";
    if (a==0xa000 && b==0xa100) return "Stock table";
    if (a==0xa000 && b==a) return "A000 candidate";
    if (a==0xa100 && b==a) return "A100 control";
    return "Unknown table";
}
