// SPDX-License-Identifier: GPL-3.0-only
#include "../src/panel.h"
#include <assert.h>
#include <string.h>

static int lcd, writes, bad_read, drop, fail_after_write;
static int exchange(const uint8_t *cmd, size_t len, uint8_t *reply)
{
    if (reply) {
        assert(len == 8 && !memcmp(cmd, (uint8_t[]){1,32,9,1,8,0,1,0}, 8));
        if (bad_read == 1) return -1;
        memcpy(reply, (uint8_t[]){1,32,9,17,16,0,1,0,lcd,9,0,0,0,0,0,0}, 16);
        if (bad_read == 2) reply[2] = 4;
        if (bad_read == 3) reply[8] = 16;
        if (bad_read == 4) reply[12] = 1;
    } else {
        assert(len == 12 && cmd[9] < 16);
        assert(!memcmp(cmd, (uint8_t[]){1,32,4,1,12,0,1,0,1,cmd[9],0,0}, 12));
        ++writes;
        if (!drop) lcd = cmd[9];
        if (fail_after_write) bad_read = 1;
    }
    return 0;
}

int main(void)
{
    Panel p = {0};
    lcd = 7;
    assert(panel_change(&p, LCD_READ, exchange) == 0 && p.current == lcd);
    assert(panel_change(&p, LCD_RESTORE, exchange) == 0 && writes == 0);
    assert(panel_change(&p, 16, exchange) < 0);
    for (bad_read = 4; bad_read; --bad_read)
        assert(panel_change(&p, 3, exchange) < 0 && writes == 0);
    for (int i = 0; i < LCD_COUNT; ++i)
        assert(!panel_change(&p, i, exchange) && lcd == i);
    assert(!panel_change(&p, LCD_RESTORE, exchange) && lcd == 7 && !p.pending);
    drop = 1;
    assert(panel_change(&p, 1, exchange) < 0 && lcd == 7);
    drop = 0;
    fail_after_write = 1;
    assert(panel_change(&p, 5, exchange) < 0 && lcd == 5);
    fail_after_write = bad_read = 0;
    assert(!panel_change(&p, LCD_RESTORE, exchange) && lcd == 7);
}
