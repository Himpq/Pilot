/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: MIT
 * Pilot: https://github.com/Himpq/Pilot
 * Research: https://github.com/Himpq/FireHydrant (see Pilot NOTICE.md)
 */
/* Native option picker (scr7001_1005) integration.
 * Included by pilot_menu_ui.c after ui_log() and helper declarations.
 * Per-model offsets live in targets/<model>.h. */

#define PILOT_OPT_CHOICE_KEY_BASE  0x2000u
#define PILOT_OPT_CHOICES_MAX      16u
#define PILOT_LIST_VAL_KEY_BASE    0x2020u

#define PILOT_RID_OPT_TITLE        0x02FFFF04u
#define PILOT_RID_OPT_CHOICE_BASE  0x02FFFF60u
#define PILOT_RID_LIST_VAL_BASE    0x02FFFF80u

#define PILOT_NATIVE_EXT_MAX            4u
#define PILOT_NATIVE_EXT_STOCK_ROWS_MAX 16u
#define PILOT_NATIVE_EXT_EXTRA_ROWS_MAX 12u
#define PILOT_NATIVE_EXT_TOTAL_ROWS_MAX \
    (PILOT_NATIVE_EXT_STOCK_ROWS_MAX + PILOT_NATIVE_EXT_EXTRA_ROWS_MAX)
#define PILOT_NATIVE_EXT_KEY_STRIDE     16u
#define PILOT_NATIVE_EXT_KEY_BASE       0x2100u
#define PILOT_RID_NATIVE_EXT_BASE       0x02FFF000u

typedef void *(*accessor_ptr_fn)(void *self, uint32_t key);
typedef uint32_t (*accessor_u32_fn)(void *self, uint32_t key);
typedef void (*accessor_void_fn)(void *self, uint32_t key);
typedef void (*ctrl_2a7_close_fn)(void *ctrl);

static uintptr_t g_accessor_vtable_buf[APPFW_ACCESSOR_HEADER_QWS + APPFW_ACCESSOR_SLOTS]
    __attribute__((aligned(16)));
static uintptr_t g_orig_accessor_vtable;
static accessor_ptr_fn g_orig_acc_get_group_desc;   /* slot 2   (+0x010) */
static accessor_ptr_fn g_orig_acc_get_row_desc;     /* slot 4   (+0x020) */
#ifdef APPFW_ACC_SLOT_SET_BY_KEY
static accessor_void_fn g_orig_acc_set_by_key;      /* slot 7   (+0x038) */
#endif
#ifdef APPFW_ACC_SLOT_APPLY_BY_KEY
static accessor_void_fn g_orig_acc_apply_by_key;    /* slot 11  (+0x058) */
#endif
static accessor_u32_fn g_orig_acc_is_row_visible;   /* slot 50  (+0x190) */
#ifdef APPFW_ACC_SLOT_IS_ROW_ENABLED
static accessor_u32_fn g_orig_acc_is_row_enabled;   /* slot 51  (+0x198) */
#endif
static accessor_u32_fn g_orig_acc_get_setting_val;  /* slot 82  (+0x290) */
static accessor_u32_fn g_orig_acc_item_to_group;    /* slot 94  (+0x2f0) */
static accessor_ptr_fn g_orig_acc_get_row_struct;   /* slot 203 (+0x658) */
static accessor_ptr_fn g_orig_acc_get_group_struct; /* slot 206 (+0x670) */
static ctrl_event_fn g_orig_2a7_confirm;

static uint8_t g_stock_opt_desc[APPFW_OPT_DESC_SIZE] __attribute__((aligned(16)));
static uint8_t g_stock_opt_row[APPFW_OPT_ROW_SIZE] __attribute__((aligned(16)));
static uint8_t g_opt_setting_desc[APPFW_OPT_DESC_SIZE] __attribute__((aligned(16)));
static uint8_t g_opt_rows[PILOT_OPT_CHOICES_MAX][APPFW_OPT_ROW_SIZE]
    __attribute__((aligned(16)));
static uint8_t g_list_val_descs[PILOT_LIST_ITEMS_MAX][APPFW_OPT_DESC_SIZE]
    __attribute__((aligned(16)));
static uint8_t g_list_val_rows[PILOT_LIST_ITEMS_MAX][APPFW_OPT_ROW_SIZE]
    __attribute__((aligned(16)));
static const char *g_list_val_strings[PILOT_LIST_ITEMS_MAX];
static void *g_list_val_sprites[PILOT_LIST_ITEMS_MAX];

static int g_pilot_2a7_active;
static size_t g_pilot_2a7_mod_idx;
static size_t g_pilot_2a7_row_idx;
static uint32_t g_pilot_2a7_cur_value;
static uint32_t g_pilot_2a7_choice_count;
static const char *g_opt_title_string = "";
static const char *g_opt_choice_strings[PILOT_OPT_CHOICES_MAX];

typedef void (*native_opt_apply_fn)(uint32_t item_key);

struct pilot_native_ext_slot {
    int registered;
    int initialized;
    PilotUiNativeOptionExt spec;
    uint32_t key_base;
    uint32_t rid_base;
    uint32_t stock_count;
    const uint8_t *orig_rows;
    native_opt_apply_fn orig_apply;
    uint8_t desc[APPFW_OPT_DESC_SIZE] __attribute__((aligned(16)));
    uint8_t rows[PILOT_NATIVE_EXT_TOTAL_ROWS_MAX][APPFW_OPT_ROW_SIZE]
        __attribute__((aligned(16)));
};

static struct pilot_native_ext_slot g_native_exts[PILOT_NATIVE_EXT_MAX];

static void pilot_native_ext_apply_dispatch(size_t slot_idx, uint32_t item_key)
{
    if (slot_idx >= PILOT_NATIVE_EXT_MAX)
        return;
    struct pilot_native_ext_slot *ext = &g_native_exts[slot_idx];
    if (!ext->registered || !ext->initialized)
        return;
    int is_extra = (item_key >= ext->key_base &&
                    item_key < ext->key_base + (uint32_t)ext->spec.extra_count);
    size_t extra_idx = is_extra ? (size_t)(item_key - ext->key_base) : 0u;
    int handled = 0;
    if (ext->spec.on_apply)
        handled = ext->spec.on_apply(item_key, is_extra, extra_idx, ext->spec.user);
    if (!handled && !is_extra && ext->orig_apply)
        ext->orig_apply(item_key);
}

static void pilot_native_ext_apply_0(uint32_t k) { pilot_native_ext_apply_dispatch(0u, k); }
static void pilot_native_ext_apply_1(uint32_t k) { pilot_native_ext_apply_dispatch(1u, k); }
static void pilot_native_ext_apply_2(uint32_t k) { pilot_native_ext_apply_dispatch(2u, k); }
static void pilot_native_ext_apply_3(uint32_t k) { pilot_native_ext_apply_dispatch(3u, k); }

static const native_opt_apply_fn k_native_ext_apply_thunks[PILOT_NATIVE_EXT_MAX] = {
    pilot_native_ext_apply_0,
    pilot_native_ext_apply_1,
    pilot_native_ext_apply_2,
    pilot_native_ext_apply_3,
};

static struct pilot_native_ext_slot *pilot_native_ext_find_group(uint32_t group_id)
{
    for (size_t i = 0; i < PILOT_NATIVE_EXT_MAX; ++i) {
        if (g_native_exts[i].registered && g_native_exts[i].spec.group_id == group_id)
            return &g_native_exts[i];
    }
    return NULL;
}

static struct pilot_native_ext_slot *pilot_native_ext_find_key(uint32_t item_key,
                                                               size_t *out_idx)
{
    for (size_t i = 0; i < PILOT_NATIVE_EXT_MAX; ++i) {
        struct pilot_native_ext_slot *ext = &g_native_exts[i];
        if (!ext->registered || !ext->initialized)
            continue;
        if (item_key >= ext->key_base &&
            item_key < ext->key_base + (uint32_t)ext->spec.extra_count) {
            if (out_idx)
                *out_idx = (size_t)(item_key - ext->key_base);
            return ext;
        }
    }
    return NULL;
}

static const char *pilot_native_ext_lookup_rid(uint32_t rid)
{
    if (rid < PILOT_RID_NATIVE_EXT_BASE ||
        rid >= PILOT_RID_NATIVE_EXT_BASE +
                   PILOT_NATIVE_EXT_MAX * PILOT_NATIVE_EXT_KEY_STRIDE)
        return NULL;
    uint32_t off = rid - PILOT_RID_NATIVE_EXT_BASE;
    size_t slot = (size_t)(off / PILOT_NATIVE_EXT_KEY_STRIDE);
    size_t idx = (size_t)(off % PILOT_NATIVE_EXT_KEY_STRIDE);
    if (slot >= PILOT_NATIVE_EXT_MAX || !g_native_exts[slot].registered ||
        idx >= g_native_exts[slot].spec.extra_count)
        return NULL;
    const char *s = g_native_exts[slot].spec.extra_labels[idx];
    return s ? s : "";
}

static void *pilot_native_ext_materialize(struct pilot_native_ext_slot *ext,
                                          const void *orig_desc)
{
    if (!orig_desc)
        return NULL;
    if (!ext->initialized) {
        const uint8_t *od = (const uint8_t *)orig_desc;
        uint32_t stock_count = 0u;
        uintptr_t orig_rows_ptr = 0u;
        uintptr_t orig_apply_ptr = 0u;
#ifdef PILOT_MODEL_FX30
        memcpy(&stock_count, od + 0x34ull, sizeof(stock_count));
        memcpy(&orig_rows_ptr, od + 0x38ull, sizeof(orig_rows_ptr));
        memcpy(&orig_apply_ptr, od + 0x68ull, sizeof(orig_apply_ptr));
#else
        memcpy(&stock_count, od + 0x40ull, sizeof(stock_count));
        memcpy(&orig_rows_ptr, od + 0x48ull, sizeof(orig_rows_ptr));
        memcpy(&orig_apply_ptr, od + 0x78ull, sizeof(orig_apply_ptr));
#endif
        if (stock_count == 0u || stock_count > PILOT_NATIVE_EXT_STOCK_ROWS_MAX ||
            !orig_rows_ptr)
            return (void *)orig_desc;

        ext->stock_count = stock_count;
        ext->orig_rows = (const uint8_t *)orig_rows_ptr;
        ext->orig_apply = (native_opt_apply_fn)orig_apply_ptr;

        memcpy(ext->desc, od, APPFW_OPT_DESC_SIZE);
        memcpy(ext->rows, ext->orig_rows, (size_t)stock_count * APPFW_OPT_ROW_SIZE);

        /* Build virtual rows cloned from g_stock_opt_row (all-modes enabled).
         * On A6700, row+0x80 / row+0x88 are "is_disabled" callbacks queried by
         * vt[305] when desc+0x70 != 0 — leaving them 0 keeps rows white/enabled. */
        for (size_t i = 0; i < ext->spec.extra_count; ++i) {
            uint8_t *r = ext->rows[stock_count + i];
            memcpy(r, g_stock_opt_row, APPFW_OPT_ROW_SIZE);
            *(uint32_t *)(r + 0x00ull) = ext->key_base + (uint32_t)i;
            *(uint32_t *)(r + 0x04ull) = ext->rid_base + (uint32_t)i;
            *(uint32_t *)(r + 0x0Cull) = PILOT_RID_EMPTY;
#ifdef PILOT_MODEL_FX30
            memset(r + 0x18ull, 1, 9);
            *(uintptr_t *)(r + 0x38ull) = g_appfw_base + APPFW_VISIBILITY_OK_OFF;
            *(uint32_t *)(r + 0x40ull) = ext->spec.extra_values[i];
            *(uintptr_t *)(r + 0x58ull) = 0ull;
            *(uintptr_t *)(r + 0x78ull) = 0ull;
            *(uintptr_t *)(r + 0x80ull) = 0ull;
            *(uint32_t *)(r + 0x8Cull) = 0u;
            *(uintptr_t *)(r + 0x90ull) = 0ull;
#else
            *(uintptr_t *)(r + 0x40ull) = g_appfw_base + APPFW_VISIBILITY_OK_OFF;
            *(uint32_t *)(r + 0x48ull) = ext->spec.extra_values[i];
            *(uintptr_t *)(r + 0x60ull) = 0ull;
            *(uintptr_t *)(r + 0x80ull) = 0ull;
            *(uintptr_t *)(r + 0x88ull) = 0ull;
            *(uint32_t *)(r + 0x94ull) = 0u;
            *(uintptr_t *)(r + 0x98ull) = 0ull;
#endif
        }

        size_t slot_idx = (size_t)(ext - g_native_exts);
#ifdef PILOT_MODEL_FX30
        *(uint32_t *)(ext->desc + 0x34ull) =
            stock_count + (uint32_t)ext->spec.extra_count;
        *(uintptr_t *)(ext->desc + 0x38ull) = (uintptr_t)ext->rows;
        *(uintptr_t *)(ext->desc + 0x68ull) =
            (uintptr_t)k_native_ext_apply_thunks[slot_idx];
#else
        *(uint32_t *)(ext->desc + 0x40ull) =
            stock_count + (uint32_t)ext->spec.extra_count;
        *(uintptr_t *)(ext->desc + 0x48ull) = (uintptr_t)ext->rows;
        *(uintptr_t *)(ext->desc + 0x78ull) =
            (uintptr_t)k_native_ext_apply_thunks[slot_idx];
#endif
        ext->initialized = 1;
        {
            char msg[112];
            snprintf(msg, sizeof(msg),
                     "PILOT_UI_NATIVE_EXT_READY group=0x%x stock=%u extra=%zu key=0x%x",
                     ext->spec.group_id, stock_count, ext->spec.extra_count, ext->key_base);
            ui_log(msg);
        }
    } else {
        /* Keep stock rows in sync with any in-place stock visibility updates. */
        memcpy(ext->rows, ext->orig_rows, (size_t)ext->stock_count * APPFW_OPT_ROW_SIZE);
    }
    return ext->desc;
}

__attribute__((visibility("default")))
PilotStatus pilot_ui_register_native_option_ext_v1(
    const PilotUiNativeOptionExt *spec)
{
    if (!spec || spec->struct_size < sizeof(PilotUiNativeOptionExt) ||
        spec->extra_count == 0u ||
        spec->extra_count > PILOT_NATIVE_EXT_EXTRA_ROWS_MAX ||
        !spec->extra_labels || !spec->extra_values)
        return PILOT_STATUS_INVALID_ARGUMENT;

    size_t slot = PILOT_NATIVE_EXT_MAX;
    for (size_t i = 0; i < PILOT_NATIVE_EXT_MAX; ++i) {
        if (g_native_exts[i].registered &&
            g_native_exts[i].spec.group_id == spec->group_id) {
            slot = i;
            break;
        }
        if (!g_native_exts[i].registered && slot == PILOT_NATIVE_EXT_MAX)
            slot = i;
    }
    if (slot == PILOT_NATIVE_EXT_MAX)
        return PILOT_STATUS_CONFLICT;

    struct pilot_native_ext_slot *ext = &g_native_exts[slot];
    ext->initialized = 0;
    ext->spec = *spec;
    ext->key_base = PILOT_NATIVE_EXT_KEY_BASE +
                    (uint32_t)(slot * PILOT_NATIVE_EXT_KEY_STRIDE);
    ext->rid_base = PILOT_RID_NATIVE_EXT_BASE +
                    (uint32_t)(slot * PILOT_NATIVE_EXT_KEY_STRIDE);
    ext->registered = 1;
    {
        char msg[96];
        snprintf(msg, sizeof(msg),
                 "PILOT_UI_NATIVE_EXT_REG group=0x%x extra=%zu slot=%zu",
                 spec->group_id, spec->extra_count, slot);
        ui_log(msg);
    }
    return PILOT_STATUS_OK;
}

static int is_pilot_opt_choice_key(uint32_t key)
{
    return key >= PILOT_OPT_CHOICE_KEY_BASE &&
           key < PILOT_OPT_CHOICE_KEY_BASE + PILOT_OPT_CHOICES_MAX;
}

static int is_pilot_list_val_key(uint32_t key)
{
    return key >= PILOT_LIST_VAL_KEY_BASE &&
           key < PILOT_LIST_VAL_KEY_BASE + PILOT_LIST_ITEMS_MAX;
}

static int is_pilot_list_val_group(uint32_t group_id)
{
    if (!g_in_pilot_293 || !pilot_current_group())
        return 0;
    if (group_id < PILOT_ITEM_ID_BASE ||
        group_id >= PILOT_ITEM_ID_BASE + PILOT_LIST_ITEMS_MAX)
        return 0;
    const char *v = g_list_val_strings[group_id - PILOT_ITEM_ID_BASE];
    return v && v[0] != '\0';
}

static void pilot_bind_list_val_row(size_t row, const char *val_str)
{
    if (row >= PILOT_LIST_ITEMS_MAX)
        return;
    g_list_val_strings[row] = (val_str && val_str[0]) ? val_str : NULL;
    if (!g_list_val_strings[row])
        return;

    memcpy(g_list_val_descs[row], g_stock_opt_desc, APPFW_OPT_DESC_SIZE);
    *(uint32_t *)(g_list_val_descs[row] + 0x00ull) =
        PILOT_RID_LIST_ITEM_BASE + (uint32_t)row;
    *(uint32_t *)(g_list_val_descs[row] + 0x0Cull) = PILOT_RID_EMPTY;
    *(uint32_t *)(g_list_val_descs[row] + 0x20ull) = PILOT_OPT_SCREEN_ID;
#ifdef PILOT_MODEL_FX30
    memset(g_list_val_descs[row] + 0x28ull, 1, 9);
    *(uint32_t *)(g_list_val_descs[row] + 0x34ull) = 1u;
    *(uintptr_t *)(g_list_val_descs[row] + 0x38ull) =
        (uintptr_t)g_list_val_rows[row];
    *(uintptr_t *)(g_list_val_descs[row] + 0x50ull) =
        g_appfw_base + APPFW_VISIBILITY_OK_OFF;
    *(uintptr_t *)(g_list_val_descs[row] + 0x58ull) =
        g_appfw_base + APPFW_VISIBILITY_OK_OFF;
    *(uintptr_t *)(g_list_val_descs[row] + 0x60ull) = 0ull;
    *(uintptr_t *)(g_list_val_descs[row] + 0x68ull) = 0ull;
    *(uintptr_t *)(g_list_val_descs[row] + 0x88ull) = 0ull;
    *(uintptr_t *)(g_list_val_descs[row] + 0x90ull) = 0ull;
#else
    *(uint32_t *)(g_list_val_descs[row] + 0x40ull) = 1u;
    *(uintptr_t *)(g_list_val_descs[row] + 0x48ull) =
        (uintptr_t)g_list_val_rows[row];
    *(uintptr_t *)(g_list_val_descs[row] + 0x60ull) =
        g_appfw_base + APPFW_VISIBILITY_OK_OFF;
    *(uintptr_t *)(g_list_val_descs[row] + 0x68ull) =
        g_appfw_base + APPFW_VISIBILITY_OK_OFF;
    *(uintptr_t *)(g_list_val_descs[row] + 0x70ull) = 0ull;
    *(uintptr_t *)(g_list_val_descs[row] + 0x78ull) = 0ull;
    *(uintptr_t *)(g_list_val_descs[row] + 0x98ull) = 0ull;
    *(uintptr_t *)(g_list_val_descs[row] + 0xA0ull) = 0ull;
#endif

    memcpy(g_list_val_rows[row], g_stock_opt_row, APPFW_OPT_ROW_SIZE);
    *(uint32_t *)(g_list_val_rows[row] + 0x00ull) =
        PILOT_LIST_VAL_KEY_BASE + (uint32_t)row;
    *(uint32_t *)(g_list_val_rows[row] + 0x04ull) =
        PILOT_RID_LIST_VAL_BASE + (uint32_t)row;
    *(uint32_t *)(g_list_val_rows[row] + 0x0Cull) = PILOT_RID_EMPTY;
#ifdef PILOT_MODEL_FX30
    memset(g_list_val_rows[row] + 0x18ull, 1, 9);
    *(uintptr_t *)(g_list_val_rows[row] + 0x38ull) =
        g_appfw_base + APPFW_VISIBILITY_OK_OFF;
    *(uint32_t *)(g_list_val_rows[row] + 0x40ull) = 0u;
    *(uintptr_t *)(g_list_val_rows[row] + 0x58ull) = 0ull;
    *(uintptr_t *)(g_list_val_rows[row] + 0x78ull) =
        g_appfw_base + APPFW_VISIBILITY_OK_OFF;
    *(uint32_t *)(g_list_val_rows[row] + 0x8Cull) = 0u;
    *(uintptr_t *)(g_list_val_rows[row] + 0x90ull) = 0ull;
#else
    *(uint32_t *)(g_list_val_rows[row] + 0x48ull) = 0u;
    *(uintptr_t *)(g_list_val_rows[row] + 0x60ull) = 0ull;
    *(uintptr_t *)(g_list_val_rows[row] + 0x80ull) =
        g_appfw_base + APPFW_VISIBILITY_OK_OFF;
    *(uint32_t *)(g_list_val_rows[row] + 0x94ull) = 0u;
    *(uintptr_t *)(g_list_val_rows[row] + 0x98ull) = 0ull;
#endif
}

static PilotUiOption *fn_picker;
static uint32_t fn_return_item;
#ifdef APPFW_ACC_SLOT_FN_LIST
static _Atomic int fn_ready;
static void *fn_title(void *desc, uint32_t group, const uintptr_t *caller);
#endif

static void *pilot_acc_get_group_desc_hook(void *self, uint32_t group_id)
{
    if (g_in_pilot_293 || g_pilot_2a7_active) {
        if (group_id == PILOT_OPT_GROUP_ID)
            return g_opt_setting_desc;
        if (is_pilot_list_val_group(group_id))
            return g_list_val_descs[group_id - PILOT_ITEM_ID_BASE];
    }
    struct pilot_native_ext_slot *ext = pilot_native_ext_find_group(group_id);
    if (ext) {
        void *orig = g_orig_acc_get_group_desc(self, group_id);
        return pilot_native_ext_materialize(ext, orig);
    }
#ifdef APPFW_ACC_SLOT_FN_LIST
    if (fn_ready && (uintptr_t)__builtin_return_address(0) == g_appfw_base + APPFW_FN_TITLE_DESC_RETURN) {
        const uintptr_t *frame = __builtin_frame_address(0);
        return fn_title(g_orig_acc_get_group_desc(self, group_id), group_id,
                        (const uintptr_t *)frame[0]);
    }
#endif
    return g_orig_acc_get_group_desc(self, group_id);
}

static void *pilot_acc_get_row_desc_hook(void *self, uint32_t item_key)
{
    if (g_in_pilot_293 || g_pilot_2a7_active) {
#ifdef PILOT_MODEL_FX30
        /* On FX30, slot 4 (0x1dbe034) returns uint32_t *(row + 0x40) (choice value),
         * while slot 189 (0x1dbcf14) returns the opt_row struct pointer. */
        if (is_pilot_opt_choice_key(item_key))
            return (void *)(uintptr_t)(item_key - PILOT_OPT_CHOICE_KEY_BASE);
        if (is_pilot_list_val_key(item_key))
            return (void *)(uintptr_t)0u;
#else
        if (is_pilot_opt_choice_key(item_key))
            return g_opt_rows[item_key - PILOT_OPT_CHOICE_KEY_BASE];
        if (is_pilot_list_val_key(item_key))
            return g_list_val_rows[item_key - PILOT_LIST_VAL_KEY_BASE];
#endif
    }
    size_t ext_idx = 0u;
    struct pilot_native_ext_slot *ext = pilot_native_ext_find_key(item_key, &ext_idx);
    if (ext) {
#ifdef PILOT_MODEL_FX30
        return (void *)(uintptr_t)ext->spec.extra_values[ext_idx];
#else
        return ext->rows[ext->stock_count + ext_idx];
#endif
    }
    return g_orig_acc_get_row_desc(self, item_key);
}

static uint32_t pilot_acc_is_row_visible_hook(void *self, uint32_t item_key)
{
    if (g_in_pilot_293 || g_pilot_2a7_active) {
        if (is_pilot_opt_choice_key(item_key))
            return (item_key - PILOT_OPT_CHOICE_KEY_BASE) < g_pilot_2a7_choice_count
                       ? 1u
                       : 0u;
        if (is_pilot_list_val_key(item_key)) {
            const char *v = g_list_val_strings[item_key - PILOT_LIST_VAL_KEY_BASE];
            return (v && v[0]) ? 1u : 0u;
        }
    }
    size_t ext_idx = 0u;
    struct pilot_native_ext_slot *ext = pilot_native_ext_find_key(item_key, &ext_idx);
    if (ext) {
        if (ext->spec.is_visible)
            return ext->spec.is_visible(ext_idx, ext->spec.user) ? 1u : 0u;
        return 1u;
    }
    return g_orig_acc_is_row_visible(self, item_key);
}

#ifdef APPFW_ACC_SLOT_IS_ROW_ENABLED
static uint32_t pilot_acc_is_row_enabled_hook(void *self, uint32_t item_key)
{
    if (g_in_pilot_293 || g_pilot_2a7_active) {
        if (is_pilot_opt_choice_key(item_key))
            return (item_key - PILOT_OPT_CHOICE_KEY_BASE) < g_pilot_2a7_choice_count
                       ? 1u
                       : 0u;
        if (is_pilot_list_val_key(item_key)) {
            const char *v = g_list_val_strings[item_key - PILOT_LIST_VAL_KEY_BASE];
            return (v && v[0]) ? 1u : 0u;
        }
    }
    size_t ext_idx = 0u;
    struct pilot_native_ext_slot *ext = pilot_native_ext_find_key(item_key, &ext_idx);
    if (ext) {
        if (ext->spec.is_visible)
            return ext->spec.is_visible(ext_idx, ext->spec.user) ? 1u : 0u;
        return 1u;
    }
    return g_orig_acc_is_row_enabled(self, item_key);
}
#endif

static uint32_t pilot_acc_item_to_group_hook(void *self, uint32_t item_key);

#if defined(APPFW_ACC_SLOT_SET_BY_KEY) || defined(APPFW_ACC_SLOT_APPLY_BY_KEY)
static int pilot_native_ext_try_intercept(void *self, uint32_t item_key,
                                          unsigned vt_slot)
{
    uint32_t group_id = pilot_acc_item_to_group_hook(self, item_key);
    struct pilot_native_ext_slot *ext = pilot_native_ext_find_group(group_id);
    if (!ext)
        return 0;
    int is_extra = (ext->initialized &&
                    item_key >= ext->key_base &&
                    item_key < ext->key_base + (uint32_t)ext->spec.extra_count);
    size_t extra_idx = is_extra ? (size_t)(item_key - ext->key_base) : 0u;
    int handled = 0;
    if (ext->spec.on_apply)
        handled = ext->spec.on_apply(item_key, is_extra, extra_idx, ext->spec.user);
    {
        char msg[112];
        snprintf(msg, sizeof(msg),
                 "PILOT_UI_NATIVE_EXT_APPLY vt=%u group=0x%x key=0x%x extra=%d idx=%zu handled=%d",
                 vt_slot, group_id, item_key, is_extra, extra_idx, handled);
        ui_log(msg);
    }
    return handled || is_extra;
}
#endif

#ifdef APPFW_ACC_SLOT_SET_BY_KEY
static void pilot_acc_set_by_key_hook(void *self, uint32_t item_key)
{
    if (pilot_native_ext_try_intercept(self, item_key, APPFW_ACC_SLOT_SET_BY_KEY))
        return;
    g_orig_acc_set_by_key(self, item_key);
}
#endif

#ifdef APPFW_ACC_SLOT_APPLY_BY_KEY
static void pilot_acc_apply_by_key_hook(void *self, uint32_t item_key)
{
    if (pilot_native_ext_try_intercept(self, item_key, APPFW_ACC_SLOT_APPLY_BY_KEY))
        return;
    g_orig_acc_apply_by_key(self, item_key);
}
#endif

static uint32_t pilot_acc_get_setting_val_hook(void *self, uint32_t group_id)
{
    if (g_in_pilot_293 || g_pilot_2a7_active) {
        if (group_id == PILOT_OPT_GROUP_ID)
            return g_pilot_2a7_cur_value;
        if (is_pilot_list_val_group(group_id))
            return 0u;
    }
    struct pilot_native_ext_slot *ext = pilot_native_ext_find_group(group_id);
    if (ext && ext->spec.get_override_value) {
        uint32_t override_val = 0u;
        if (ext->spec.get_override_value(&override_val, ext->spec.user))
            return override_val;
    }
    return g_orig_acc_get_setting_val(self, group_id);
}

static uint32_t pilot_acc_item_to_group_hook(void *self, uint32_t item_key)
{
    if (g_in_pilot_293 || g_pilot_2a7_active) {
        if (is_pilot_opt_choice_key(item_key))
            return PILOT_OPT_GROUP_ID;
        if (is_pilot_list_val_key(item_key))
            return PILOT_ITEM_ID_BASE + (item_key - PILOT_LIST_VAL_KEY_BASE);
    }
    struct pilot_native_ext_slot *ext = pilot_native_ext_find_key(item_key, NULL);
    if (ext)
        return ext->spec.group_id;
    return g_orig_acc_item_to_group(self, item_key);
}

static void *pilot_acc_get_row_struct_hook(void *self, uint32_t item_key)
{
    if (g_in_pilot_293 || g_pilot_2a7_active) {
        if (is_pilot_opt_choice_key(item_key))
            return g_opt_rows[item_key - PILOT_OPT_CHOICE_KEY_BASE];
        if (is_pilot_list_val_key(item_key))
            return g_list_val_rows[item_key - PILOT_LIST_VAL_KEY_BASE];
    }
    size_t ext_idx = 0u;
    struct pilot_native_ext_slot *ext = pilot_native_ext_find_key(item_key, &ext_idx);
    if (ext)
        return ext->rows[ext->stock_count + ext_idx];
    return g_orig_acc_get_row_struct(self, item_key);
}

static void *pilot_acc_get_group_struct_hook(void *self, uint32_t group_id)
{
    if (!g_in_pilot_293 && !g_pilot_2a7_active)
        return g_orig_acc_get_group_struct(self, group_id);
    /* vtable[+0x4c0] (slot 152, is_nonsetting_group) simply checks
     * (vtable[+0x670](group_id) != NULL). Returning NULL for setting-backed
     * virtual groups (0x2A7 picker group and 0x293 rows with right-aligned
     * values) makes 0x293 take the setting path (0x22cd1b8) to render the
     * right-aligned value string instead of the nonsetting '>' arrow, while
     * rows without values fall through to g_item_nonsetting_descs[row] ('>'). */
    if (group_id == PILOT_OPT_GROUP_ID || is_pilot_list_val_group(group_id))
        return NULL;
    return g_orig_acc_get_group_struct(self, group_id);
}

static void pilot_2a7_prepare_choices(const char *title,
                                      const char *const *choices,
                                      size_t count,
                                      uint32_t current_index)
{
    if (count > PILOT_OPT_CHOICES_MAX)
        count = PILOT_OPT_CHOICES_MAX;
    if (count == 0u)
        return;
    if (current_index >= count)
        current_index = 0u;

    g_opt_title_string = title ? title : "";
    g_pilot_2a7_choice_count = (uint32_t)count;
    g_pilot_2a7_cur_value = current_index;

    memcpy(g_opt_setting_desc, g_stock_opt_desc, APPFW_OPT_DESC_SIZE);
    *(uint32_t *)(g_opt_setting_desc + 0x00ull) = PILOT_RID_OPT_TITLE;
    *(uint32_t *)(g_opt_setting_desc + 0x0Cull) = PILOT_RID_EMPTY;
    *(uint32_t *)(g_opt_setting_desc + 0x20ull) = PILOT_OPT_SCREEN_ID;
#ifdef PILOT_MODEL_FX30
    memset(g_opt_setting_desc + 0x28ull, 1, 9);
    *(uint32_t *)(g_opt_setting_desc + 0x34ull) = (uint32_t)count;
    *(uintptr_t *)(g_opt_setting_desc + 0x38ull) = (uintptr_t)g_opt_rows;
    *(uintptr_t *)(g_opt_setting_desc + 0x50ull) =
        g_appfw_base + APPFW_VISIBILITY_OK_OFF;
    *(uintptr_t *)(g_opt_setting_desc + 0x58ull) =
        g_appfw_base + APPFW_VISIBILITY_OK_OFF;
    *(uintptr_t *)(g_opt_setting_desc + 0x60ull) = 0ull;
    *(uintptr_t *)(g_opt_setting_desc + 0x68ull) = 0ull;
    *(uintptr_t *)(g_opt_setting_desc + 0x88ull) = 0ull;
    *(uintptr_t *)(g_opt_setting_desc + 0x90ull) = 0ull;
#else
    *(uint32_t *)(g_opt_setting_desc + 0x40ull) = (uint32_t)count;
    *(uintptr_t *)(g_opt_setting_desc + 0x48ull) = (uintptr_t)g_opt_rows;
    *(uintptr_t *)(g_opt_setting_desc + 0x60ull) =
        g_appfw_base + APPFW_VISIBILITY_OK_OFF;
    /* 0x22cdc44 checks [desc + 0x68] != 0 before calling vtable[+0x290];
     * keep a non-NULL stub here so get_cur_item() queries our vtable hook
     * instead of returning 0 (which highlights empty rows). */
    *(uintptr_t *)(g_opt_setting_desc + 0x68ull) =
        g_appfw_base + APPFW_VISIBILITY_OK_OFF;
    *(uintptr_t *)(g_opt_setting_desc + 0x70ull) = 0ull;
    *(uintptr_t *)(g_opt_setting_desc + 0x78ull) = 0ull;
    *(uintptr_t *)(g_opt_setting_desc + 0x98ull) = 0ull;
    *(uintptr_t *)(g_opt_setting_desc + 0xA0ull) = 0ull;
#endif

    for (size_t i = 0; i < count; ++i) {
        g_opt_choice_strings[i] = choices[i] ? choices[i] : "";
        memcpy(g_opt_rows[i], g_stock_opt_row, APPFW_OPT_ROW_SIZE);
        *(uint32_t *)(g_opt_rows[i] + 0x00ull) =
            PILOT_OPT_CHOICE_KEY_BASE + (uint32_t)i;
        *(uint32_t *)(g_opt_rows[i] + 0x04ull) =
            PILOT_RID_OPT_CHOICE_BASE + (uint32_t)i;
        *(uint32_t *)(g_opt_rows[i] + 0x0Cull) = PILOT_RID_EMPTY;
#ifdef PILOT_MODEL_FX30
        memset(g_opt_rows[i] + 0x18ull, 1, 9);
        *(uintptr_t *)(g_opt_rows[i] + 0x38ull) =
            g_appfw_base + APPFW_VISIBILITY_OK_OFF;
        *(uint32_t *)(g_opt_rows[i] + 0x40ull) = (uint32_t)i;
        *(uintptr_t *)(g_opt_rows[i] + 0x58ull) = 0ull;
        *(uintptr_t *)(g_opt_rows[i] + 0x78ull) =
            g_appfw_base + APPFW_VISIBILITY_OK_OFF;
        *(uint32_t *)(g_opt_rows[i] + 0x8Cull) = 0u;
        *(uintptr_t *)(g_opt_rows[i] + 0x90ull) = 0ull;
#else
        *(uint32_t *)(g_opt_rows[i] + 0x48ull) = (uint32_t)i;
        *(uintptr_t *)(g_opt_rows[i] + 0x60ull) = 0ull;
        *(uintptr_t *)(g_opt_rows[i] + 0x80ull) =
            g_appfw_base + APPFW_VISIBILITY_OK_OFF;
        *(uint32_t *)(g_opt_rows[i] + 0x94ull) = 0u;
        *(uintptr_t *)(g_opt_rows[i] + 0x98ull) = 0ull;
#endif
    }
}

static void pilot_2a7_apply_selection(uint32_t choice_index);

static uint32_t pilot_2a7_confirm_hook(void *ctrl, void *ev)
{
    if (g_pilot_2a7_active && ctrl && g_appfw_base) {
        const uint32_t *cur = pilot_menu_id_ptr(APPFW_GET_CUR_ITEM_OFF);
        if (cur && *cur == PILOT_OPT_GROUP_ID) {
            typedef const uint32_t *(*get_id_ptr_fn)(void);
            get_id_ptr_fn get_focused =
                (get_id_ptr_fn)(g_appfw_base + APPFW_2A7_GET_FOCUSED_OFF);
            const uint32_t *focused = get_focused ? get_focused() : NULL;
            uint32_t key = focused ? *focused : 0u;
            if (is_pilot_opt_choice_key(key)) {
                uint32_t choice_idx = key - PILOT_OPT_CHOICE_KEY_BASE;
                if (fn_picker) {
                    if (pilot_apply_choice(fn_picker, choice_idx)) ui_log("PILOT_FN_DISPATCH");
                } else pilot_2a7_apply_selection(choice_idx);
            }
            g_pilot_2a7_active = 0;
            uint32_t *item_p = pilot_menu_id_ptr(APPFW_GET_CUR_ITEM_OFF);
            if (item_p)
                *item_p = fn_picker ? fn_return_item : PILOT_ITEM_ID_BASE + (uint32_t)g_pilot_2a7_row_idx;
            fn_picker = NULL;
            ctrl_2a7_close_fn close_fn =
                (ctrl_2a7_close_fn)(g_appfw_base + APPFW_2A7_CLOSE_OFF);
            if (close_fn)
                close_fn(ctrl);
            return 1u;
        }
    }
    if (ctrl && g_appfw_base) {
        const uint32_t *cur = pilot_menu_id_ptr(APPFW_GET_CUR_ITEM_OFF);
        if (cur) {
            struct pilot_native_ext_slot *ext = pilot_native_ext_find_group(*cur);
            if (ext) {
                typedef const uint32_t *(*get_id_ptr_fn)(void);
                get_id_ptr_fn get_focused =
                    (get_id_ptr_fn)(g_appfw_base + APPFW_2A7_GET_FOCUSED_OFF);
                const uint32_t *focused = get_focused ? get_focused() : NULL;
                uint32_t key = focused ? *focused : 0u;
                int is_extra = (ext->initialized &&
                                key >= ext->key_base &&
                                key < ext->key_base + (uint32_t)ext->spec.extra_count);
                size_t extra_idx = is_extra ? (size_t)(key - ext->key_base) : 0u;
                int handled = 0;
                if (ext->spec.on_apply)
                    handled = ext->spec.on_apply(key, is_extra, extra_idx, ext->spec.user);
                {
                    char msg[112];
                    snprintf(msg, sizeof(msg),
                             "PILOT_UI_NATIVE_EXT_CONFIRM group=0x%x key=0x%x extra=%d idx=%zu handled=%d",
                             *cur, key, is_extra, extra_idx, handled);
                    ui_log(msg);
                }
                if (handled || is_extra) {
                    ctrl_2a7_close_fn close_fn =
                        (ctrl_2a7_close_fn)(g_appfw_base + APPFW_2A7_CLOSE_OFF);
                    if (close_fn)
                        close_fn(ctrl);
                    return 1u;
                }
            }
        }
    }
    return g_orig_2a7_confirm ? g_orig_2a7_confirm(ctrl, ev) : 1u;
}

#ifdef APPFW_ACC_SLOT_FN_LIST
#include "pilot_fn_native.inc"
#endif

static int install_pilot_option_2a7(void)
{
    uintptr_t got_acc = 0, got_2a7_confirm = 0;
    if (g_api->memory_read(g_appfw_base + APPFW_GOT_ISNAV_TABLE, &got_acc,
                           sizeof(got_acc)) != PILOT_STATUS_OK ||
        g_api->memory_read(g_appfw_base + APPFW_GOT_2A7_CONFIRM,
                           &got_2a7_confirm,
                           sizeof(got_2a7_confirm)) != PILOT_STATUS_OK) {
        ui_log("PILOT_UI_ERR 2a7 got read failed");
        return 0;
    }
    if (got_acc != g_appfw_base + APPFW_ACCESSOR_VTABLE_OFF) {
        ui_log("PILOT_UI_ERR unexpected accessor vtable GOT");
        return 0;
    }
    if (read_appfw_bytes(got_acc, g_accessor_vtable_buf,
                         sizeof(g_accessor_vtable_buf)) != PILOT_STATUS_OK ||
        g_api->memory_read(g_appfw_base + APPFW_STOCK_OPT_DESC_OFF,
                           g_stock_opt_desc,
                           APPFW_OPT_DESC_SIZE) != PILOT_STATUS_OK ||
        g_api->memory_read(g_appfw_base + APPFW_STOCK_OPT_ROW_OFF,
                           g_stock_opt_row,
                           APPFW_OPT_ROW_SIZE) != PILOT_STATUS_OK) {
        ui_log("PILOT_UI_ERR 2a7 template read failed");
        return 0;
    }

    uintptr_t *vt = g_accessor_vtable_buf + APPFW_ACCESSOR_HEADER_QWS;
    g_orig_accessor_vtable = got_acc;
    g_orig_acc_get_group_desc   = (accessor_ptr_fn)vt[APPFW_ACC_SLOT_GET_GROUP_DESC];
    g_orig_acc_get_row_desc     = (accessor_ptr_fn)vt[APPFW_ACC_SLOT_GET_ROW_DESC];
#ifdef APPFW_ACC_SLOT_SET_BY_KEY
    g_orig_acc_set_by_key       = (accessor_void_fn)vt[APPFW_ACC_SLOT_SET_BY_KEY];
#endif
#ifdef APPFW_ACC_SLOT_APPLY_BY_KEY
    g_orig_acc_apply_by_key     = (accessor_void_fn)vt[APPFW_ACC_SLOT_APPLY_BY_KEY];
#endif
    g_orig_acc_is_row_visible   = (accessor_u32_fn)vt[APPFW_ACC_SLOT_IS_ROW_VISIBLE];
#ifdef APPFW_ACC_SLOT_IS_ROW_ENABLED
    g_orig_acc_is_row_enabled   = (accessor_u32_fn)vt[APPFW_ACC_SLOT_IS_ROW_ENABLED];
#endif
    g_orig_acc_get_setting_val  = (accessor_u32_fn)vt[APPFW_ACC_SLOT_GET_SETTING_VAL];
    g_orig_acc_item_to_group    = (accessor_u32_fn)vt[APPFW_ACC_SLOT_ITEM_TO_GROUP];
    g_orig_acc_get_row_struct   = (accessor_ptr_fn)vt[APPFW_ACC_SLOT_GET_ROW_STRUCT];
    g_orig_acc_get_group_struct = (accessor_ptr_fn)vt[APPFW_ACC_SLOT_GET_GROUP_STRUCT];

    vt[APPFW_ACC_SLOT_GET_GROUP_DESC]   = (uintptr_t)pilot_acc_get_group_desc_hook;
    vt[APPFW_ACC_SLOT_GET_ROW_DESC]     = (uintptr_t)pilot_acc_get_row_desc_hook;
#ifdef APPFW_ACC_SLOT_SET_BY_KEY
    vt[APPFW_ACC_SLOT_SET_BY_KEY]       = (uintptr_t)pilot_acc_set_by_key_hook;
#endif
#ifdef APPFW_ACC_SLOT_APPLY_BY_KEY
    vt[APPFW_ACC_SLOT_APPLY_BY_KEY]     = (uintptr_t)pilot_acc_apply_by_key_hook;
#endif
    vt[APPFW_ACC_SLOT_IS_ROW_VISIBLE]   = (uintptr_t)pilot_acc_is_row_visible_hook;
#ifdef APPFW_ACC_SLOT_IS_ROW_ENABLED
    vt[APPFW_ACC_SLOT_IS_ROW_ENABLED]   = (uintptr_t)pilot_acc_is_row_enabled_hook;
#endif
    vt[APPFW_ACC_SLOT_GET_SETTING_VAL]  = (uintptr_t)pilot_acc_get_setting_val_hook;
    vt[APPFW_ACC_SLOT_ITEM_TO_GROUP]    = (uintptr_t)pilot_acc_item_to_group_hook;
    vt[APPFW_ACC_SLOT_GET_ROW_STRUCT]   = (uintptr_t)pilot_acc_get_row_struct_hook;
    vt[APPFW_ACC_SLOT_GET_GROUP_STRUCT] = (uintptr_t)pilot_acc_get_group_struct_hook;

#ifdef APPFW_ACC_SLOT_FN_LIST
    PilotStatus fn_status = pilot_fn_load(&g_fn_map, g_api->file);
    char fn_report[96];
    snprintf(fn_report, sizeof(fn_report), "PILOT_FN_LOAD status=%d first=%u movie=%u",
             fn_status, g_fn_map.slots[0].id, g_fn_map.slots[PILOT_FN_BANK].id);
    ui_log(fn_report);
    /* Never overwrite an unreadable map with a new, empty one. */
    int fn_installed = (fn_status == PILOT_STATUS_OK || fn_status == PILOT_STATUS_NOT_FOUND) &&
        vt[APPFW_ACC_SLOT_FN_LIST] == g_appfw_base + APPFW_FN_LIST_OFF &&
        vt[APPFW_FN_PAGE_SLOT] == g_appfw_base + APPFW_FN_PAGE_LAST &&
        patch_got_ptr(g_appfw_base + APPFW_FN_PANEL_CONFIRM_GOT, g_appfw_base + APPFW_FN_PANEL_CONFIRM,
                      (uintptr_t)fn_panel_confirm) == PILOT_STATUS_OK &&
        patch_got_ptr(g_appfw_base + APPFW_FN_SLOT_CONFIRM_GOT, g_appfw_base + APPFW_FN_SLOT_CONFIRM,
                      (uintptr_t)fn_slot_confirm) == PILOT_STATUS_OK &&
        patch_got_ptr(g_appfw_base + APPFW_FN_PICK_GOT, g_appfw_base + APPFW_FN_PICK,
                      (uintptr_t)fn_pick) == PILOT_STATUS_OK;
    if (fn_installed) {
        g_orig_fn_page = (fn_page_fn)vt[APPFW_FN_PAGE_SLOT];
        vt[APPFW_FN_PAGE_SLOT] = (uintptr_t)fn_page;
        g_orig_fn_list = (fn_list_fn)vt[APPFW_ACC_SLOT_FN_LIST];
        vt[APPFW_ACC_SLOT_FN_LIST] = (uintptr_t)pilot_fn_list_hook;
    }
#endif
    g_orig_2a7_confirm = (ctrl_event_fn)got_2a7_confirm;

    if (patch_got_ptr(g_appfw_base + APPFW_GOT_ISNAV_TABLE, got_acc,
                      (uintptr_t)g_accessor_vtable_buf) != PILOT_STATUS_OK ||
        patch_got_ptr(g_appfw_base + APPFW_GOT_2A7_CONFIRM, got_2a7_confirm,
                      (uintptr_t)pilot_2a7_confirm_hook) != PILOT_STATUS_OK) {
        ui_log("PILOT_UI_ERR 2a7 GOT patch failed");
        return 0;
    }

#ifdef APPFW_ACC_SLOT_FN_LIST
    if (fn_installed) {
        fn_text_init();
#ifdef APPFW_FN_PANEL_INIT_SLOT
        if (patch_got_ptr(g_appfw_base + APPFW_FN_PANEL_INIT_SLOT,
                          g_appfw_base + APPFW_FN_PANEL_INIT, (uintptr_t)fn_panel_init) != PILOT_STATUS_OK ||
            !pilot_ap_patch_call(g_api, g_appfw_base + APPFW_FN_CTRL_ROW_CALL,
                                 g_appfw_base + APPFW_FN_CTRL_ITEM, (uintptr_t)fn_ctrl_row_item) ||
            !pilot_ap_patch_call(g_api, g_appfw_base + APPFW_FN_VIEW_ROW_CALL,
                                 g_appfw_base + APPFW_FN_VIEW_ITEM, (uintptr_t)fn_view_row_item)) {
            ui_log("PILOT_FN_FOCUS unavailable");
            return 1; /* Leave all Fn callbacks forwarding to stock. */
        }
#endif
        if (patch_got_ptr(g_appfw_base + APPFW_FN_PANEL_UPDATE_SLOT,
                          g_appfw_base + APPFW_FN_PANEL_UPDATE, (uintptr_t)fn_update_panel) != PILOT_STATUS_OK ||
            patch_got_ptr(g_appfw_base + APPFW_FN_SETUP_UPDATE_SLOT,
                          g_appfw_base + APPFW_FN_SETUP_UPDATE, (uintptr_t)fn_update_setup) != PILOT_STATUS_OK) {
            ui_log("PILOT_FN_ICON unavailable");
            return 1;
        }
        fn_ready = 1;
        ui_log("PILOT_FN_LIST installed");
    }
#endif
    ui_log("PILOT_UI_2A7_READY group=0x536 screen=0x2a7");
    return 1;
}
