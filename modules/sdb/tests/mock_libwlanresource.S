/*
 * Minimal AArch64 stand-in for the A7 C II 2.01 libWlanResource.so.
 * Only the entry words, b.ne target and basic return behaviour used by
 * pilot_wifi.h are reproduced.  This is a test fixture loaded by
 * test_wifi_hook_install_aarch64.c under qemu-user; it contains no camera
 * code and is never installed on a camera.
 */
    .text

    .p2align 2
    .global wlanResource_res
    .type wlanResource_res, %function
wlanResource_res:
    cmp     w0, #8
    b.ne    .Lres_other
    stp     x29, x30, [sp, #-0x20]!
    mov     x29, sp
    mov     w0, #0x11
    ldp     x29, x30, [sp], #0x20
    ret
    .space  0x94 - (. - wlanResource_res)
.Lres_other:
    mov     w0, #0x22
    ret
    .size   wlanResource_res, . - wlanResource_res

    .p2align 2
    .global wlanResource_sus
    .type wlanResource_sus, %function
wlanResource_sus:
    stp     x29, x30, [sp, #-0x40]!
    mov     x29, sp
    stp     x19, x20, [sp, #0x10]
    mov     w0, #0x33
    ldp     x19, x20, [sp, #0x10]
    ldp     x29, x30, [sp], #0x40
    ret
    .size   wlanResource_sus, . - wlanResource_sus

    .p2align 2
    .global _Z9startWlanbhh
    .type _Z9startWlanbhh, %function
_Z9startWlanbhh:
    stp     x29, x30, [sp, #-0x50]!
    mov     x29, sp
    stp     x21, x22, [sp, #0x20]
    uxtb    w22, w0
    mov     w0, #0
    ldp     x21, x22, [sp, #0x20]
    ldp     x29, x30, [sp], #0x50
    ret
    .size   _Z9startWlanbhh, . - _Z9startWlanbhh

    .p2align 2
    .global _Z8stopWlanb
    .type _Z8stopWlanb, %function
_Z8stopWlanb:
    mov     w0, #0
    ret
    .size   _Z8stopWlanb, . - _Z8stopWlanb

    .section .note.GNU-stack,"",@progbits
