/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot
 * Research: https://github.com/Himpq/FireHydrant (see Pilot NOTICE.md)
 */
osal_msg_size    = 0x00B369D3;
orig_nonzero_cmd = 0x00461007;
orig_zero_cmd    = 0x0046100F;
orig_free_msg    = 0x00461021;
SECTIONS
{
  .patch 0x00b797b0 : {
    *(.hook)
    . = ALIGN(4);
    *(.text*)
    /* Reserved tail of the device's 624-byte handler. Fail on overlap. */
    . = 0x268;
    LONG(osal_msg_size)
    LONG(0)
  }
  .rodata : { *(.rodata*) }
  .data : { *(.data*) }
  .bss : { *(.bss*) }
  /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment) *(.ARM.attributes) }
}
ASSERT(fx30_size_call == ADDR(.patch) + 0x12, "FX30 message-size call moved")
