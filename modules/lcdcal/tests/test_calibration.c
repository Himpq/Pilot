// SPDX-License-Identifier: GPL-3.0-only
#include "../src/vph.h"
#include <assert.h>

static uint8_t mem[0x2300000], saved[0x84ba];
static int attempts, fail_at, fail_twice;
static PilotStatus read_cp(uint64_t a, void *v, size_t len)
{
    assert(!(a%4) && !(len%4) && a+len <= sizeof mem);
    memcpy(v, mem+a, len);
    return 0;
}
static PilotStatus patch_cp(uint64_t a, const void *old, const void *v, size_t len)
{
    assert(a >= SOURCE && a+len <= SOURCE+sizeof saved);
    assert(!memcmp(mem+a, old, len));
    if (++attempts == fail_at || attempts == fail_twice) return PILOT_STATUS_IO;
    memcpy(mem+a, v, len);
    return 0;
}

static int immediate;
static PilotStatus write_cp(uint64_t a, const void *v, size_t len)
{
    assert(a == REFRESH && len == 4 && !mem[a] && *(const uint32_t *)v == 1);
    if (++attempts == fail_at) return PILOT_STATUS_IO;
    if (!immediate) memcpy(mem+a, v, len);
    return PILOT_STATUS_OK;
}

int main(void)
{
    PilotCpMemApi cp = {.struct_size=sizeof cp, .read=read_cp, .patch=patch_cp, .write=write_cp};
    Session session = {0};
    int params[PARAMS] = {0};
    Calibration stock = {.matrix={512,0,0,0,512,0,0,0,512}}, next;
    for (int c = 0; c < 3; c++)
        for (int i = 0; i < 49; i++) stock.curve[c][i] = i*26+c;
    assert(compose(&stock, params, &next) && !memcmp(&next, &stock, sizeof stock));
    for (int k = 0; k < PARAMS; k++) {
        params[k] = 7;
        assert(compose(&stock, params, &next) && memcmp(&next, &stock, sizeof stock));
        params[k] = 0;
    }
    for (int k = 0; k < 256; k++) {
        for (int i = 0; i < PARAMS; i++) params[i] = (k>>i & 1) ? 7 : -7;
        assert(compose(&stock, params, &next));
        for (int c = 0; c < 3; c++)
            for (int i = 0; i <= 48; i += 48) assert(stock.curve[c][i] == next.curve[c][i]);
    }
    memcpy(mem+0x54cac8, "\xf0\xb5\x03\xaf\x2d\xe9\x00\x0b\xda\xb0\x4a\xf2\xd0\x78\x04\x46", 16);
    mem[MODE] = 1;
    assert(!change_calibration(&session, &cp, params) && attempts == 0);
    mem[ROUTE] = 1;
    assert(!change_calibration(&session, &cp, params) && attempts == 0);
    memset(mem+SOURCE, 0x55, sizeof saved);
    for (int i = 0; i < 2; i++) {
        memcpy(mem+SOURCE+0x5738+i*0x82, stock.matrix, 18);
        for (int c = 0; c < 3; c++)
            memcpy(mem+SOURCE+0x61b6+0x160*i+c*0x70, stock.curve[c], 98);
    }
    memcpy(saved, mem+SOURCE, sizeof saved);
    for (fail_at = 1; fail_at <= 5; fail_at++) {
        attempts = 0;
        assert(change_calibration(&session, &cp, params) == 0);
        assert(!memcmp(saved, mem+SOURCE, sizeof saved));
    }
    attempts = 0;
    fail_at = 3;
    fail_twice = 4;
    assert(change_calibration(&session, &cp, params) == -1 && session.recovery);
    fail_at = fail_twice = 0;
    assert(!change_calibration(&session, &cp, NULL) && !session.recovery);
    assert(!memcmp(saved, mem+SOURCE, sizeof saved));
    mem[REFRESH] = 0;
    for (int mode = 1; mode <= 2; mode++) {
        mem[MODE] = mode;
        assert(change_calibration(&session, &cp, params) == 1);
        assert(session.active && mem[REFRESH]);
        mem[REFRESH] = 0;
        assert(change_calibration(&session, &cp, params) == 1 && !mem[REFRESH]);
    }
    assert(change_calibration(&session, &cp, NULL) == 1);
    assert(!memcmp(saved, mem+SOURCE, sizeof saved));
    mem[REFRESH] = 0;
    immediate = 1;
    assert(change_calibration(&session, &cp, params) == 1 && session.active && !mem[REFRESH]);
    assert(change_calibration(&session, &cp, NULL) == 1 && !session.active && !mem[REFRESH]);
    assert(!memcmp(saved, mem+SOURCE, sizeof saved));
    immediate = 0;
#ifdef LCDCAL_QEMU
    mem[MODE] = mem[REFRESH] = 0;
    mem[KIND] = 7;
    memset(mem+SOURCE, 0, sizeof saved);
    mem[SOURCE+0x82ae] = 1;
    memcpy(saved, mem+SOURCE, sizeof saved);
    for (fail_at = 1; fail_at <= 8; ++fail_at) {
        attempts = 0;
        assert(!change_calibration(&session, &cp, params));
        assert(!memcmp(saved, mem+SOURCE, sizeof saved));
    }
    fail_at = 0;
    assert(change_calibration(&session, &cp, params) == 1 && session.generated);
    assert(session.applied.curve[0][48] == 1280 && mem[REFRESH]);
    mem[REFRESH] = 0;
    static uint8_t applied[sizeof saved];
    memcpy(applied, mem+SOURCE, sizeof saved);
    for (fail_at = 1; fail_at <= 8; ++fail_at) {
        attempts = 0;
        assert(change_calibration(&session, &cp, NULL) <= 0);
        assert(!memcmp(applied, mem+SOURCE, sizeof applied));
    }
    fail_at = 0;
    assert(change_calibration(&session, &cp, NULL) == 1 && !session.generated);
    assert(!memcmp(saved, mem+SOURCE, sizeof saved));
#endif
}
