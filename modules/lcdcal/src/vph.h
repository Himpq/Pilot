// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "pilot_compat.h"
#include "calibration.h"

// CP 2.00: 0x1f76b4 maps LCD to output 2, 0xbc5812 subtracts 2.
// Only use slot zero when it points to the populated hardware dispatch table.
enum {
    ROUTE = 0x019ca308, SOURCE = 0x02268fa0, MODE = 0x0229a7f8,
    KIND = 0x0229ac6c, REFRESH = 0x0229a890
};

typedef struct {
    uint32_t matrix, curve;
} Layout;
typedef struct {
    Layout layout;
    Calibration base, applied;
    int active, recovery;
#ifdef LCDCAL_QEMU
    int generated;
#endif
    Calibration interrupted, previous;
} Session;

static int word(const PilotCpMemApi *cp, uint32_t addr, uint32_t *out)
{
    return cp->read(addr, out, 4) == PILOT_STATUS_OK;
}

static int identify(const PilotCpMemApi *cp, Layout *layout)
{
    static const uint8_t entry[] = {0xf0,0xb5,0x03,0xaf,0x2d,0xe9,0,0x0b,
                                    0xda,0xb0,0x4a,0xf2,0xd0,0x78,0x04,0x46};
    uint8_t bytes[16];
    uint32_t mode, kind, route, flags;
    if (!PM_CP_HAS(cp, patch) || !cp->read ||
        cp->read(0x54cac8, bytes, sizeof bytes) || memcmp(bytes, entry, sizeof entry) ||
        !word(cp, ROUTE, &route) || route != 1 ||
        !word(cp, MODE, &mode) || !word(cp, KIND, &kind)) return 0;
    // CP 0x54cafe selects 21 source pairs including two versions of mode 4.
    if (mode >= 1 && mode <= 20) {
        unsigned i = mode - 1 + (mode > 4 || (mode == 4 && kind == 5));
        layout->matrix = SOURCE + 0x5738 + 0x82*i;
        layout->curve = SOURCE + 0x61b6 + 0x160*i;
    } else {
        // Default: bypassed, synthesized and R/B override paths are excluded.
        if (!word(cp, SOURCE+0x82ac, &flags) || !(flags & 255) || !(flags & 0xff00) ||
            !word(cp, SOURCE+0x53e4, &flags) || !(flags & 0xff0000) ||
            !word(cp, SOURCE+0x82b8, &flags) || (flags & 0xff00) == 256) return 0;
        layout->matrix = SOURCE + 0x54d4;
        layout->curve = SOURCE + 0x552a;
    }
    return 1;
}

static int same_layout(Layout a, Layout b)
{
    return a.matrix == b.matrix && a.curve == b.curve;
}

// Preserve adjacent halfwords for Pilot DMA. patch compares before writing.
static int transfer(const PilotCpMemApi *cp, Layout l, Calibration *readback,
                    const Calibration *expected, const Calibration *replacement)
{
    for (int i = 0; i < 4; i++) {
        uint32_t addr = i ? l.curve + (i-1)*0x70 : l.matrix;
        size_t off = addr & 3, size = i ? 98 : 18;
        uint8_t before[100], after[100];
        size_t len = size + 2;
        if (cp->read(addr-off, before, len)) return 0;
        if (readback) {
            memcpy(i ? readback->curve[i-1] : readback->matrix, before+off, size);
            continue;
        }
        const void *old = i ? expected->curve[i-1] : expected->matrix;
        const void *next = i ? replacement->curve[i-1] : replacement->matrix;
        if (!memcmp(before+off, next, size)) continue;
        if (memcmp(before+off, old, size)) return 0;
        memcpy(after, before, len);
        memcpy(after+off, next, size);
        if (cp->patch(addr-off, before, after, len)) return 0;
    }
    return 1;
}

// CP may consume the flag before patch() verifies its write. Only
// persistent calibration data should use compare-and-verify.
static int request_refresh(const PilotCpMemApi *cp)
{
    uint32_t busy, flag = 1;
    return PM_CP_HAS(cp, write) && word(cp, REFRESH, &busy) && !busy &&
           cp->write(REFRESH, &flag, sizeof flag) == PILOT_STATUS_OK;
}

#ifdef LCDCAL_QEMU
// A blank virtual panel has no EEPROM profile. Only stage slot zero on
// the observed 2.00 LCD path. The CP still selects and programs the tables.
static int blank_panel(const PilotCpMemApi *cp, Layout *l)
{
    uint32_t mode, kind, flags, route, control, override;
    uint8_t signature[8];
    if (!PM_CP_HAS(cp, patch) || !cp->read ||
        cp->read(0x54cac8, signature, 8) ||
        memcmp(signature, "\xf0\xb5\x03\xaf\x2d\xe9\x00\x0b", 8) ||
        !word(cp, ROUTE, &route) || route != 1 ||
        !word(cp, MODE, &mode) || mode != 0 ||
        !word(cp, KIND, &kind) || kind != 7 ||
        !word(cp, SOURCE+0x82ac, &flags) || flags != 0x10000 ||
        !word(cp, SOURCE+0x53e4, &control) || control ||
        !word(cp, SOURCE+0x82b8, &override) || (override & 0xff00)) return 0;
    *l = (Layout){SOURCE+0x54d4, SOURCE+0x552a};
    return 1;
}

static Calibration linear_panel(void)
{
    Calibration data = {.matrix={512,0,0,0,512,0,0,0,512}};
    for (int c = 0; c < 3; ++c)
        for (int i = 0; i < 49; ++i)
            data.curve[c][i] = i <= 16 ? 16*i : 256+32*(i-16);
    return data;
}

// Enable last, disable first. Matrix B shares the selector, so populate
// its Q8 identity too. Never replace a non-blank auxiliary matrix.
static int select_generated(const PilotCpMemApi *cp, int enable)
{
    const uint32_t off = 0x10000, on = 0x10101, zero = 0;
    uint8_t blank[24] = {0}, identity[24] = {0}, current[24];
    const uint32_t b = SOURCE+0x54f8;
    identity[3] = identity[11] = identity[19] = 1;
    if (cp->read(b, current, sizeof current)) return 0;
    if (memcmp(current, enable ? blank : identity, sizeof current)) return 0;
    if (!enable && cp->patch(SOURCE+0x82ac, &on, &off, 4)) return 0;
    if (cp->patch(b, enable ? blank : identity, enable ? identity : blank, sizeof current)) {
        if (!enable) cp->patch(SOURCE+0x82ac, &off, &on, 4);
        return 0;
    }
    if (cp->patch(SOURCE+0x53e4, enable ? &zero : &off, enable ? &off : &zero, 4)) {
        cp->patch(b, enable ? identity : blank, enable ? blank : identity, sizeof current);
        if (!enable) cp->patch(SOURCE+0x82ac, &off, &on, 4);
        return 0;
    }
    if (enable && cp->patch(SOURCE+0x82ac, &off, &on, 4)) {
        cp->patch(SOURCE+0x53e4, &off, &zero, 4);
        cp->patch(b, identity, blank, sizeof current);
        return 0;
    }
    return 1;
}

static int change_generated(Session *s, const PilotCpMemApi *cp, const int *params, Layout l)
{
    const Calibration empty = {0}, base = linear_panel();
    Calibration next = base, current;
    if (!transfer(cp, l, &current, NULL, NULL) ||
        memcmp(&current, s->active ? &s->applied : &empty, sizeof current) ||
        (params && !compose(&base, params, &next))) return 0;
    int enable = memcmp(&next, &base, sizeof next) != 0;
    if (!enable) next = empty;
    if (!memcmp(&current, &next, sizeof current)) return 1;
    if (!enable && !select_generated(cp, 0)) return -1;
    int switched = 0;
    if (!transfer(cp, l, NULL, &current, &next)) goto undo;
    if (enable && !s->active) {
        if (!select_generated(cp, 1)) goto undo;
        switched = 1;
    }
    Layout check;
    if (!(enable ? identify(cp, &check) : blank_panel(cp, &check)) ||
        !same_layout(l, check) || !request_refresh(cp)) goto undo;
    s->layout = l;
    s->applied = next;
    s->generated = s->active = enable;
    return 1;
undo:
    if (switched && !select_generated(cp, 0)) return -1;
    if (!transfer(cp, l, NULL, &next, &current)) return -1;
    if (!enable && !select_generated(cp, 1)) return -1;
    return 0;
}
#endif

static int change_calibration(Session *s, const PilotCpMemApi *cp, const int *params)
{
    Layout l, check;
    Calibration current, next;
    uint32_t busy;
    if (!s->active && !s->recovery && !params) return 1;
    if (!PM_CP_HAS(cp, patch) || !cp->read || !word(cp, REFRESH, &busy) || busy) return 0;
#ifdef LCDCAL_QEMU
    if (!s->active && blank_panel(cp, &l)) return change_generated(s, cp, params, l);
    if (s->generated) {
        if (!identify(cp, &l) || !same_layout(l, s->layout)) return 0;
        return change_generated(s, cp, params, l);
    }
#endif
    if (!identify(cp, &l)) return 0;
    // A failed DMA can leave a mix of old and new blocks. Only undo
    // recognized blocks, and never take that mix as a new factory baseline.
    if (s->recovery) {
        if (!transfer(cp, s->layout, NULL, &s->interrupted, &s->previous)) return -1;
        if (same_layout(l, s->layout) && !request_refresh(cp)) return -1;
        s->recovery = 0;
        return 0; // Re-read the active mode on the next user action.
    }
    if (s->active && !same_layout(l, s->layout)) {
        // The old source can become active again. Restore it before switching.
        if (!transfer(cp, s->layout, NULL, &s->applied, &s->base)) return 0;
        s->active = 0;
        if (!params) return 1;
    }
    if (!transfer(cp, l, &current, NULL, NULL)) return 0;
    if (!s->active) {
        s->base = current;
        s->layout = l;
    } else if (memcmp(&s->applied, &current, sizeof current)) return 0;
    next = s->base;
    if (params && !compose(&s->base, params, &next)) return 0;
    if (!memcmp(&current, &next, sizeof next)) return 1;
    if (!transfer(cp, l, NULL, &current, &next) ||
        !identify(cp, &check) || !same_layout(l, check) ||
        !request_refresh(cp)) {
        if (!transfer(cp, l, NULL, &next, &current)) {
            s->interrupted = next;
            s->previous = current;
            s->recovery = 1;
            return -1;
        }
        return 0;
    }
    s->applied = next;
    s->active = memcmp(&s->base, &next, sizeof next) != 0;
    return 1;
}
