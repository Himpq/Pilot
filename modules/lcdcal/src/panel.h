// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdint.h>
#include <stddef.h>

enum { LCD_READ = -1, LCD_RESTORE = -2, LCD_COUNT = 16 };
typedef int (*Exchange)(const uint8_t *, size_t, uint8_t *);
typedef struct {
    int original, pending;
    int current;
} Panel;

static int read_panel(Exchange exchange)
{
    // CP VdfDisplayCmdGetPanelColor (0x6b2694, 0x6b26b6).
    static const uint8_t get[] = {1,32,9,1,8,0,1,0};
    uint8_t reply[16] = {0};
    if (exchange(get, sizeof get, reply) || reply[0] != 1 || reply[1] != 32 ||
        reply[2] != 9 || reply[3] != 17 || reply[4] != sizeof reply ||
        reply[5] || reply[6] != 1 || reply[7] || reply[8] >= LCD_COUNT ||
        reply[12] || reply[13] || reply[14] || reply[15])
        return -1;
    return reply[8];
}

static int panel_change(Panel *p, int request, Exchange exchange)
{
    if (request < LCD_RESTORE || request >= LCD_COUNT) return -1;
    p->current = read_panel(exchange);
    if (p->current < 0) return -1;
    if (request == LCD_READ) return 0;
    if (request == LCD_RESTORE) {
        if (!p->pending) return 0;
        request = p->original;
    }
    if (!p->pending) p->original = p->current;
    if (p->current != request) {
        // CP 0x6b3c8e validates the mask and index. 0x6b3cc0 dispatches
        // bit 0 to the panel, bit 1 to the EVF. Never set the EVF bit.
        const uint8_t set[] = {1,32,4,1,12,0,1,0,1,(uint8_t)request,0,0};
        if (exchange(set, sizeof set, NULL)) return -1;
        // Retain the original even if the confirmation times out.
        p->pending = 1;
        p->current = read_panel(exchange);
        if (p->current != request) return -1;
    }
    p->pending = p->current != p->original;
    return 0;
}
