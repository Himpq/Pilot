/*
 * End-to-end offline test of pilot_wifi_install_sus_res_hooks() against a
 * mock libWlanResource.so under qemu-aarch64.  It exercises dlsym, the
 * A7 C II word checks, shared-pool allocation, entry patching, callbacks and
 * the full original-function replay.  It does not touch any camera library.
 *
 * Usage:
 *   qemu-aarch64 -L <aarch64 libc prefix> test_wifi_hook_install_aarch64 \
 *       /path/to/libWlanResource.so
 */
#include "../hardware/pilot_wifi.h"

#include <assert.h>
#include <dlfcn.h>
#include <stdio.h>

static volatile int g_sus_calls;
static volatile int g_res_calls;

static void on_suspend(void)
{
    __atomic_fetch_add(&g_sus_calls, 1, __ATOMIC_SEQ_CST);
}

static void on_resume(void)
{
    __atomic_fetch_add(&g_res_calls, 1, __ATOMIC_SEQ_CST);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    void *handle = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!handle) {
        fprintf(stderr, "dlopen %s: %s\n", argv[1], dlerror());
        return 1;
    }

    assert(pilot_wifi_start_hw(handle) == 0);

    int sus_hooked = 0;
    int res_hooked = 0;
    pilot_wifi_install_sus_res_hooks(handle, &sus_hooked, &res_hooked,
                                     on_suspend, on_resume);
    assert(sus_hooked == 1);
    assert(res_hooked == 1);

    typedef int (*res_fn)(int, int);
    typedef int (*sus_fn)(void);
    res_fn res = (res_fn)dlsym(handle, PILOT_WIFI_RES_SYMBOL);
    sus_fn sus = (sus_fn)dlsym(handle, PILOT_WIFI_SUS_SYMBOL);
    assert(res != NULL && sus != NULL);

    assert(res(8, 0x55) == 0x11);   /* event 8 -> original site+0x08 path */
    assert(res(7, 0x55) == 0x22);   /* other event -> original b.ne target */
    assert(g_res_calls == 2);
    assert(g_sus_calls == 0);
    assert(sus() == 0x33);
    assert(g_sus_calls == 1);
    assert(g_res_calls == 2);

    /* Sticky flags: a second bring-up attempt must not reinstall the hooks. */
    pilot_wifi_install_sus_res_hooks(handle, &sus_hooked, &res_hooked,
                                     on_suspend, on_resume);
    assert(sus_hooked == 1 && res_hooked == 1);
    assert(sus() == 0x33);
    assert(res(8, 0) == 0x11);
    assert(g_sus_calls == 2);
    assert(g_res_calls == 3);

    assert(pilot_wifi_start_hw(handle) == 0);
    printf("AArch64 SDB hook installation: pass\n");
    return 0;
}
