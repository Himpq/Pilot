/* SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot | Research: https://github.com/Himpq/FireHydrant */
/* pilot_burst — FX30 continuous-drive speed submenu exposure.
 *
 * Runtime equivalent of the QEMU-verified static patch profile
 * qemu/workspace/fx30-qemu/tools/patch-appfw-burst.py (burst-v7):
 * seven product-gate bytes are flipped 00 -> 01 in the loaded appFw.so
 * image through the framework's verified memory_patch API.
 *
 * Runtime VAs (FX30 6.01): RX file==va; RW menu records va=file+0x10000.
 *
 * FX30 6.01 only. The gate preimages do not validate the native functions
 * or live support-map layout, and per-gate updates are not transactional.
 */

#include "pilot.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

PILOT_DECLARE_MODULE_MODEL();

struct gate {
    uintptr_t address;
    const char *name;
};

static const struct gate kGatesBurst[] = {
    { 0x37A963Cu, "drive_product_support" },    /* drive value 1 support bit         */
    { 0x37E0CD4u, "speed_param_support" },      /* speed parameter 0x666 support     */
    { 0x4325DB2u, "continuous_row_visibility" },/* continuous row +0x1B+col7         */
    { 0x4383295u, "speed_row0_visibility" },    /* speed table value 0 +0x0E+col7    */
    { 0x43832E5u, "speed_row1_visibility" },
    { 0x4383335u, "speed_row2_visibility" },
    { 0x4383385u, "speed_row3_visibility" },
};

/* Static v7 patches are present before appFw construction. Pilot applies them
 * later, after two extra pieces of runtime state may already exist:
 *
 * 1. the support records are copied into unordered-map nodes at startup;
 * 2. the product-adaptation engine turns unsupported params into reference
 *    counted inhibition states.
 *
 * The module therefore also updates the copied nodes and, if adaptation has
 * already run, invokes the original adaptation function in remove/patch/add
 * order. This preserves non-product runtime prohibitions instead of clearing
 * the BSS validity bytes or replacing validity callbacks. */
#define APPFW_PRODUCT_CURRENT_FN   0x16F0728u
#define APPFW_PRODUCT_ADAPT_FN     0x27022A0u
#define APPFW_PRODUCT_MANAGER_SLOT 0x821FBE0u
#define APPFW_WHOLE_SUPPORT_FN     0x295F20Cu
#define APPFW_VALUE_SUPPORT_FN     0x295FA9Cu
#define APPFW_WHOLE_SUPPORT_MAP    0x8E2BEC8u
#define APPFW_ENUM_SUPPORT_MAP     0x8E2BF70u
#define APPFW_DRIVE_INHIBIT_HEAD   0x831EBE4u
#define APPFW_DRIVE_INHIBIT_VALUE1 0x831EBE6u
#define APPFW_SPEED_INHIBIT_HEAD   0x8321720u

#define APPFW_PARAM_DRIVE          0x421u
#define APPFW_PARAM_SPEED          0x666u
#define APPFW_VALUE_CONTINUOUS     1u

typedef uint32_t (*appfw_product_current_fn)(void);
typedef void (*appfw_product_adapt_fn)(void *, uint32_t, uint32_t);
typedef uint32_t (*appfw_whole_support_fn)(uint32_t, uint32_t, uint32_t);
typedef uint32_t (*appfw_value_support_fn)(uint32_t, uint32_t, uint32_t, uint32_t);

static void log_line(const PilotApi *api, const char *text)
{
    if (api->mlog && api->mlog->print)
        (void)api->mlog->print(api->mlog, text);
    else if (api->log && api->log->print)
        (void)api->log->print(text);
}

/* appFw.so is dlopen'd at a nonzero load bias: the framework's
 * memory_patch takes absolute runtime addresses, so every static VA
 * must be relocated. Same approach as the upstream SDK's
 * pm_find_so_base(): first r-x mapping of the library at offset 0. */
static uintptr_t find_so_base(const char *soname)
{
    FILE *f = fopen("/proc/self/maps", "r");
    if (!f) return 0;
    char line[512];
    uintptr_t base = 0;
    while (fgets(line, sizeof(line), f)) {
        unsigned long long lo = 0, hi = 0, off = 0;
        char perms[8] = {0};
        if (!strstr(line, soname)) continue;
        if (sscanf(line, "%llx-%llx %7s %llx", &lo, &hi, perms, &off) == 4 &&
            off == 0 && perms[0] == 'r') {
            base = (uintptr_t)lo;
            break;
        }
    }
    fclose(f);
    return base;
}

static uintptr_t load_ptr(uintptr_t address)
{
    return *(volatile const uintptr_t *)address;
}

static uint32_t load_u32(uintptr_t address)
{
    return *(volatile const uint32_t *)address;
}

static uint8_t load_u8(uintptr_t address)
{
    return *(volatile const uint8_t *)address;
}

static int map_ready(uintptr_t map)
{
    return load_ptr(map) != 0 && load_ptr(map + 8) != 0;
}

/* The support maps use libstdc++-style unordered-map nodes. Their first
 * intrusive-list link is at map+0x10; each node stores next at +0 and the
 * copied 8-byte (u32 key, u32 bool) record at +8. Heap nodes are outside the
 * framework's appFw-only memory_patch range, so update the verified low byte
 * directly after walking the original container. */
static int patch_bool_node(uintptr_t map, uint32_t key)
{
    if (!map_ready(map)) return -1;
    uintptr_t node = load_ptr(map + 0x10);
    for (size_t depth = 0; node && depth < 4096; ++depth) {
        if (load_u32(node + 8) == key) {
            uint8_t *value = (uint8_t *)(node + 12);
            if (*value == 0) {
                *value = 1;
                return 1;
            }
            return *value == 1 ? 2 : -2;
        }
        node = load_ptr(node);
    }
    return node ? -3 : 0;
}

static int patch_enum_bool_node(uintptr_t outer_map, uint32_t param, uint32_t value)
{
    if (!map_ready(outer_map)) return -1;
    uintptr_t node = load_ptr(outer_map + 0x10);
    for (size_t depth = 0; node && depth < 4096; ++depth) {
        if (load_u32(node + 8) == param)
            return patch_bool_node(node + 0x10, value);
        node = load_ptr(node);
    }
    return node ? -3 : 0;
}

static void read_inhibition_state(uintptr_t base, uint8_t out[7])
{
    out[0] = load_u8(base + APPFW_DRIVE_INHIBIT_HEAD);
    out[1] = load_u8(base + APPFW_DRIVE_INHIBIT_VALUE1);
    out[2] = load_u8(base + APPFW_SPEED_INHIBIT_HEAD);
    for (size_t i = 0; i < 4; ++i)
        out[3 + i] = load_u8(base + APPFW_SPEED_INHIBIT_HEAD + 1 + i);
}

static int inhibition_any(const uint8_t state[7])
{
    for (size_t i = 0; i < 7; ++i) {
        if (state[i]) return 1;
    }
    return 0;
}

static void log_inhibition_state(const PilotApi *api, const char *tag,
                                 const uint8_t state[7])
{
    char line[160];
    int n = snprintf(line, sizeof(line),
                     "burst: inhibition %s drive=%02x/%02x speed=%02x/%02x/%02x/%02x/%02x",
                     tag, state[0], state[1], state[2], state[3], state[4],
                     state[5], state[6]);
    if (n > 0) log_line(api, line);
}

__attribute__((visibility("default")))
PilotStatus pilot_module_init(const PilotApi *api)
{
    if (!api || api->abi_version < PILOT_ABI_VERSION ||
        api->struct_size < sizeof(PilotApi))
        return PILOT_STATUS_INVALID_ARGUMENT;
    if (!(api->feature_flags & PILOT_FEATURE_APPFW_MEMORY) || !api->memory_patch)
        return PILOT_STATUS_UNSUPPORTED;

    uintptr_t base = find_so_base("appFw.so");
    if (!base) {
        log_line(api, "burst: err=no_appfw_base");
        return PILOT_STATUS_SYSTEM;
    }

    static const uint8_t zero = 0x00u;
    static const uint8_t one = 0x01u;
    const size_t count = sizeof(kGatesBurst) / sizeof(kGatesBurst[0]);
    int patched = 0, conflicts = 0;
    char line[224];

    appfw_product_current_fn product_current =
        (appfw_product_current_fn)(base + APPFW_PRODUCT_CURRENT_FN);
    appfw_product_adapt_fn product_adapt =
        (appfw_product_adapt_fn)(base + APPFW_PRODUCT_ADAPT_FN);
    appfw_whole_support_fn whole_support =
        (appfw_whole_support_fn)(base + APPFW_WHOLE_SUPPORT_FN);
    appfw_value_support_fn value_support =
        (appfw_value_support_fn)(base + APPFW_VALUE_SUPPORT_FN);

    uint8_t before[7], after[7];
    read_inhibition_state(base, before);
    log_inhibition_state(api, "before", before);

    uint32_t product = product_current();
    uintptr_t manager = load_ptr(base + APPFW_PRODUCT_MANAGER_SLOT);
    uint8_t adaptation_initialized = 0;
    uint32_t stored_product = 0;
    if (manager) {
        adaptation_initialized = load_u8(manager + 0x78);
        stored_product = load_u32(manager + 0x7c);
    }

    int whole_query_before = -1;
    int enum_query_before = -1;
    if (map_ready(base + APPFW_WHOLE_SUPPORT_MAP))
        whole_query_before = (int)whole_support(APPFW_PARAM_SPEED, product, 0);
    if (map_ready(base + APPFW_ENUM_SUPPORT_MAP))
        enum_query_before = (int)value_support(APPFW_PARAM_DRIVE,
                                               APPFW_VALUE_CONTINUOUS,
                                               product, 0);

    /* If adaptation already ran while the copied support bits were false,
     * first remove that product contribution using the unpatched runtime
     * maps. If it has not run yet, patching now is enough: the later startup
     * pass will see the patched support bits and never add those counts. */
    int reevaluate = 0;
    if (inhibition_any(before)) {
        if (manager && adaptation_initialized) {
            product_adapt((void *)manager, stored_product, 0);
            reevaluate = 1;
        } else {
            int n = snprintf(line, sizeof(line),
                             "burst: adaptation-not-ready manager=%lx initialized=%u",
                             (unsigned long)manager,
                             (unsigned int)adaptation_initialized);
            if (n > 0) log_line(api, line);
        }
    }

    for (size_t i = 0; i < count; ++i) {
        PilotStatus st = api->memory_patch(base + kGatesBurst[i].address, &zero, &one, 1);
        if (st == PILOT_STATUS_OK) {
            ++patched;
        } else {
            int n = snprintf(line, sizeof(line),
                             "burst: gate %s status %d",
                             kGatesBurst[i].name, (int)st);
            if (n > 0) log_line(api, line);
            if (st == PILOT_STATUS_CONFLICT)
                ++conflicts;
        }
    }

    int whole_node_status = patch_bool_node(base + APPFW_WHOLE_SUPPORT_MAP,
                                            APPFW_PARAM_SPEED);
    int enum_node_status = patch_enum_bool_node(base + APPFW_ENUM_SUPPORT_MAP,
                                                APPFW_PARAM_DRIVE,
                                                APPFW_VALUE_CONTINUOUS);

    if (reevaluate)
        product_adapt((void *)manager, product, 1);

    int whole_query_after = -1;
    int enum_query_after = -1;
    if (map_ready(base + APPFW_WHOLE_SUPPORT_MAP))
        whole_query_after = (int)whole_support(APPFW_PARAM_SPEED, product, 0);
    if (map_ready(base + APPFW_ENUM_SUPPORT_MAP))
        enum_query_after = (int)value_support(APPFW_PARAM_DRIVE,
                                              APPFW_VALUE_CONTINUOUS,
                                              product, 0);

    read_inhibition_state(base, after);
    log_inhibition_state(api, "after", after);

    int n = snprintf(line, sizeof(line),
                     "burst: patched %d/%d gates (conflicts %d) nodes=%d/%d query=%d/%d>%d/%d reeval=%d product=%u/%u",
                     patched, (int)count, conflicts,
                     whole_node_status, enum_node_status,
                     whole_query_before, enum_query_before,
                     whole_query_after, enum_query_after,
                     reevaluate, stored_product, product);
    if (n > 0) log_line(api, line);

    /* Conflicts mean a gate was already non-zero (e.g. statically patched
     * firmware): treat as already-enabled. Only hard failures count here. */
    if (patched + conflicts == 0)
        return PILOT_STATUS_SYSTEM;
    return PILOT_STATUS_OK;
}
