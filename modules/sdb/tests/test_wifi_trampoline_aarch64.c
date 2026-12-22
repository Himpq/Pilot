/*
 * Execute the generated AArch64 stubs under qemu-user.  This checks the
 * register save/restore, callback call, original-event replay and both
 * wlanResource_res branch targets without touching a camera or its Wi-Fi.
 *
 * Build/run on a Linux host with an AArch64 cross compiler and qemu-aarch64:
 *   aarch64-linux-gnu-gcc -std=c11 -O2 -DPILOT_MODEL_A7C2 \
 *       -I sdk -I patch modules/sdb/tests/test_wifi_trampoline_aarch64.c \
 *       -o /tmp/test_sdb_trampoline
 *   qemu-aarch64 -L /usr/aarch64-linux-gnu /tmp/test_sdb_trampoline
 */
#include "../hardware/pilot_wifi.h"

#include <assert.h>
#include <stdio.h>
#include <sys/mman.h>

static volatile int g_calls;

static void callback(void)
{
    __atomic_fetch_add(&g_calls, 1, __ATOMIC_SEQ_CST);
}

static uint32_t *map_near(uint64_t site)
{
    uint64_t start = (site + 0x100000ULL) & ~0xfffULL;
    for (int i = 0; i < 128; ++i) {
        uint64_t addr = start + (uint64_t)i * 0x1000ULL;
        void *mem = mmap((void *)(uintptr_t)addr, 0x1000u,
                         PROT_READ | PROT_WRITE | PROT_EXEC,
                         MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (mem == MAP_FAILED)
            continue;
        int64_t delta = (int64_t)((uintptr_t)mem - (uintptr_t)site);
        if (delta > -(1LL << 27) && delta < (1LL << 27))
            return (uint32_t *)mem;
        (void)munmap(mem, 0x1000u);
    }
    return NULL;
}

static void install_code(uint32_t *trampoline, const uint32_t *code, size_t words)
{
    memcpy(trampoline, code, words * sizeof(uint32_t));
    __builtin___clear_cache((char *)trampoline,
                            (char *)trampoline + words * sizeof(uint32_t));
}

int main(void)
{
    uint32_t *site = mmap(NULL, 0x1000u, PROT_READ | PROT_WRITE | PROT_EXEC,
                          MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    assert(site != MAP_FAILED);
    uint32_t *tramp = map_near((uint64_t)(uintptr_t)site);
    assert(tramp != NULL);

    uint32_t code[32];
    size_t words = pilot_wifi_emit_res_trampoline(
        code, sizeof(code) / sizeof(code[0]),
        (uint64_t)(uintptr_t)site, (uint64_t)(uintptr_t)tramp,
        (uintptr_t)callback);
    assert(words == 20u);

    /* site+0x08 is the equal path; site+0x94 is the original b.ne target. */
    site[0x08 / 4] = 0xaa0103e0u; /* mov x0, x1 */
    site[0x0c / 4] = 0xd65f03c0u; /* ret */
    site[0x94 / 4] = 0x91000420u; /* add x0, x1, #1 */
    site[0x98 / 4] = 0xd65f03c0u; /* ret */
    install_code(tramp, code, words);

    typedef int (*res_fn)(int, int);
    res_fn res = (res_fn)(uintptr_t)tramp;
    g_calls = 0;
    assert(res(8, 0x5555) == 0x5555);   /* event 8 -> site+0x08 */
    assert(g_calls == 1);
    assert(res(7, 0x5555) == 0x5556);   /* other event -> site+0x94 */
    assert(g_calls == 2);

    memset(site, 0, 0x1000u);
    words = pilot_wifi_emit_sus_trampoline(
        code, sizeof(code) / sizeof(code[0]),
        (uint64_t)(uintptr_t)site, (uint64_t)(uintptr_t)tramp,
        (uintptr_t)callback);
    assert(words == 20u);
    /* site+0x0c: the original prologue built a 0x40-byte frame; pop it. */
    site[0x0c / 4] = 0x5280eee0u; /* mov w0, #0x777 */
    site[0x10 / 4] = 0xa8c47bfdu; /* ldp x29, x30, [sp], #0x40 */
    site[0x14 / 4] = 0xd65f03c0u; /* ret */
    install_code(tramp, code, words);

    typedef int (*sus_fn)(void);
    sus_fn sus = (sus_fn)(uintptr_t)tramp;
    assert(sus() == 0x777);
    assert(g_calls == 3);
    printf("AArch64 SDB trampoline execution: pass\n");
    return 0;
}
