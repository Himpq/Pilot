#define _POSIX_C_SOURCE 200809L
#define _GNU_SOURCE

#include "sigma_ui.h"
#include "pilot_ui.h"

#include <stdio.h>
#include <string.h>

static uintptr_t g_appfw_base;

static uintptr_t find_appfw_base(void)
{
    FILE *fp = fopen("/proc/self/maps", "r");
    if (!fp)
        return 0;
    char line[512];
    uintptr_t base = 0;
    while (fgets(line, sizeof(line), fp)) {
        unsigned long long lo = 0, hi = 0, off = 0;
        char perms[8] = {0};
        if (sscanf(line, "%llx-%llx %7s %llx", &lo, &hi, perms, &off) == 4) {
            if (off == 0 && perms[2] == 'x' && strstr(line, SIGMA_APPFW_MODULE)) {
                base = (uintptr_t)lo;
                break;
            }
        }
    }
    fclose(fp);
    return base;
}

void sigma_cam_init(void)
{
    uintptr_t base = __atomic_load_n(&g_appfw_base, __ATOMIC_ACQUIRE);
    if (!base) {
        base = find_appfw_base();
        if (base)
            __atomic_store_n(&g_appfw_base, base, __ATOMIC_RELEASE);
    }
}

int sigma_cam_sony_get_idx(uint32_t get_off, const uint32_t *enum_vals, int count)
{
    if (!get_off || !enum_vals || count <= 0)
        return -1;
    sigma_cam_init();
    uintptr_t base = __atomic_load_n(&g_appfw_base, __ATOMIC_ACQUIRE);
    if (!base)
        return -1;

    typedef uint32_t (*SonyGetFn)(void);
    SonyGetFn fn = (SonyGetFn)(base + (uintptr_t)get_off);
    uint32_t cur = fn();
    for (int i = 0; i < count; ++i) {
        if (enum_vals[i] == cur)
            return i;
    }
    return -1;
}

void sigma_cam_sony_apply(uint32_t apply_off, uint32_t item_key)
{
    if (!apply_off || !item_key)
        return;
    sigma_cam_init();
    uintptr_t base = __atomic_load_n(&g_appfw_base, __ATOMIC_ACQUIRE);
    if (!base)
        return;

    typedef void (*SonyApplyFn)(uint32_t item_key);
    SonyApplyFn fn = (SonyApplyFn)(base + (uintptr_t)apply_off);
    fn(item_key);
}

int sigma_cam_pilot_opt_get(const char *mod_name, size_t opt_idx)
{
    if (!mod_name || !mod_name[0])
        return -1;
    PilotUiOption *opts = NULL;
    size_t cnt = 0u;
    if (pilot_ui_get_module_options(mod_name, &opts, &cnt) != PILOT_STATUS_OK ||
        !opts || opt_idx >= cnt) {
        return -1;
    }
    return (int)opts[opt_idx].value;
}

int sigma_cam_pilot_opt_set(const char *mod_name, size_t opt_idx, int value)
{
    if (!mod_name || !mod_name[0])
        return 0;
    PilotUiOption *opts = NULL;
    size_t cnt = 0u;
    if (pilot_ui_get_module_options(mod_name, &opts, &cnt) != PILOT_STATUS_OK ||
        !opts || opt_idx >= cnt) {
        return 0;
    }

    PilotUiOption *opt = &opts[opt_idx];
    if (opt->choice_count > 0u) {
        if (value < 0)
            value = 0;
        if ((size_t)value >= opt->choice_count)
            value = (int)(opt->choice_count - 1u);
    }
    opt->value = (int32_t)value;
    if (opt->on_change)
        opt->on_change(opt, opt->user);
    return 1;
}

int sigma_cam_get_region(void)
{
    sigma_cam_init();
    uintptr_t base = __atomic_load_n(&g_appfw_base, __ATOMIC_ACQUIRE);
    if (!base)
        return 0;

    typedef const uint32_t *(*PtrGetFn)(void);
    PtrGetFn fn = (PtrGetFn)(base + (uintptr_t)APPFW_REGION_PTR_FN_OFF);
    const uint32_t *p = fn();
    return (p && *p == 1u) ? 1 : 0;
}

int sigma_cam_get_movie_fmt(void)
{
    sigma_cam_init();
    uintptr_t base = __atomic_load_n(&g_appfw_base, __ATOMIC_ACQUIRE);
    if (!base)
        return 6;

    typedef uint32_t (*SonyGetFn)(void);
    SonyGetFn fn = (SonyGetFn)(base + (uintptr_t)APPFW_GET_MOVIE_FMT_OFF);
    uint32_t fmt = fn();
    return (fmt >= 6u && fmt <= 10u) ? (int)fmt : 6;
}

int sigma_cam_get_movie_fps_enum(int fmt)
{
    static const uint32_t k_fps_get_offs[5] = SIGMA_MOVIE_FPS_GETTERS;
    if (fmt < 6 || fmt > 10)
        return -1;
    sigma_cam_init();
    uintptr_t base = __atomic_load_n(&g_appfw_base, __ATOMIC_ACQUIRE);
    if (!base)
        return -1;

    typedef uint32_t (*SonyGetFn)(void);
    SonyGetFn fn = (SonyGetFn)(base + (uintptr_t)k_fps_get_offs[fmt - 6]);
    return (int)fn();
}

void sigma_cam_set_movie_fps_enum(uint32_t rate_enum)
{
    static const uint32_t k_gid26_keys[7] = SIGMA_GID26_KEYS;
    if (rate_enum >= 7u)
        return;
    sigma_cam_sony_apply(APPFW_SET_MOVIE_FPS_OFF, k_gid26_keys[rate_enum]);
}
