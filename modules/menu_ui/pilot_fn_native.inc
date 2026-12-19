/* SPDX-License-Identifier: MIT */
#include "pilot_fn_candidates.h"
#include "pilot_ap_hook.h"

#define PILOT_FN_ENTRY_BASE 0x02ffec00u
#define PILOT_FN_LABEL_BASE 0x02ffed00u
static PilotFnRows fn_rows;
typedef void (*fn_list_fn)(void *, uint32_t, PilotFnList *);
typedef void (*fn_page_fn)(void *, const uint32_t *, const PilotFnList *, void *);
static fn_list_fn g_orig_fn_list;
static fn_page_fn g_orig_fn_page;
static PilotFnMap g_fn_map;
static uint32_t fn_target, fn_bkid;

static PilotModOptReg *find_module_opt_reg(const char *module_name);

static uint32_t fn_state(uintptr_t off)
{
    return *((const uint32_t *(*)(void))(g_appfw_base + off))();
}

static PilotFnKey fn_key(uint32_t handle)
{
    PilotFnKey key = {0};
    if (handle && handle <= g_fn_count) {
        const char *name = g_fn_registry[handle].owner->module_name;
        memcpy(key.module, name, strlen(name) + 1);
        key.id = g_fn_registry[handle].local_id;
    }
    return key;
}

static uint32_t fn_slot_handle(unsigned slot)
{
    if (slot >= PILOT_FN_COUNT) return 0;
    const PilotFnKey *key = &g_fn_map.slots[slot];
    if (!key->id) return 0;
    for (size_t h = 1; h <= g_fn_count; ++h) {
        if (g_fn_registry[h].local_id == key->id &&
            !strcmp(g_fn_registry[h].owner->module_name, key->module))
            return h;
    }
    return 0;
}

static PilotUiOption *fn_find(uint32_t id, unsigned bank)
{
    if (!id || !pilot_fn_valid(id)) return NULL;
    PilotUiOption *opt = g_fn_registry[id].option;
    if (!pilot_fn_supports(opt, bank)) return NULL;
    for (size_t i = 0; i < g_mod_count; ++i) {
        if (g_mod_enabled[i] && find_module_opt_reg(g_mod_names[i]) == g_fn_registry[id].owner)
            return opt;
    }
    return NULL;
}

static const char *fn_option_text(uint32_t id, const char *const **choices);
static void fn_prepare_choices(uint32_t id, const PilotUiOption *option);

static int fn_render_label(void *sprite, uint32_t rid)
{
    if (!fn_ready) return 0;
    uint32_t base = rid & ~255u;
    if (base != PILOT_FN_ENTRY_BASE && base != PILOT_FN_LABEL_BASE) return 0;
    const PilotUiOption *e = fn_find(rid & 255, 0);
    if (!e) e = fn_find(rid & 255, 1);
    if (!e) return 0;
    const char *label = fn_option_text(rid & 255, NULL);
    /* The collapsed candidate column has only 200 pixels for the label. */
    g_orig_set_string_cstr(sprite, label);
    return 1;
}

static uint32_t fn_mode(void);

static void fn_collect(void)
{
    fn_rows = (PilotFnRows){.mode = fn_mode()};
    if (!fn_rows.mode) return;
    unsigned bank = fn_rows.mode == PILOT_FN_MOVIE;
    size_t stock = bank ? PILOT_FN_MOVIE_STOCK_ROWS : PILOT_FN_STILL_STOCK_ROWS;
    size_t limit = PILOT_FN_PAGE_ROWS - stock;
    /* Keep the same candidates when registration order changes. */
    for (size_t h = 1; h <= g_fn_count; ++h) {
        if (!fn_find(h, bank)) continue;
        size_t pos = fn_rows.count;
        while (pos) {
            uint8_t prev = fn_rows.ids[pos - 1];
            int cmp = strcmp(g_fn_registry[h].owner->module_name,
                             g_fn_registry[prev].owner->module_name);
            if (cmp > 0 || (!cmp && g_fn_registry[h].local_id > g_fn_registry[prev].local_id))
                break;
            if (pos < limit) fn_rows.ids[pos] = prev;
            --pos;
        }
        if (pos < limit) {
            fn_rows.ids[pos] = h;
            if (fn_rows.count < limit) ++fn_rows.count;
        }
    }
}

static uint32_t fn_slot_confirm(void *ctrl, void *ev)
{
    /* A later GOT patch can fail after this hook has become callable. */
    if (!fn_ready) return ((ctrl_event_fn)(g_appfw_base + APPFW_FN_SLOT_CONFIRM))(ctrl, ev);
    uint32_t target = fn_state(APPFW_FN_FOCUS);
    typedef uint32_t (*cursor_fn)(void *, uint32_t);
    uint32_t cursor = ((cursor_fn)(g_appfw_base + APPFW_FN_CURSOR_FOR_ITEM))(
        (uint8_t *)ctrl + 0x11b38, target);
    fn_target = target;
    fn_bkid = cursor >= 10 && cursor <= 33 ? PILOT_FN_FIRST + 33 - cursor : 0;

    fn_collect();
    char msg[96];
    snprintf(msg, sizeof(msg), "PILOT_FN_SLOT target=%x cursor=%u bkid=%x", target, cursor, fn_bkid);
    ui_log(msg);
    return ((ctrl_event_fn)(g_appfw_base + APPFW_FN_SLOT_CONFIRM))(ctrl, ev);
}

static uint32_t fn_mode(void)
{
    if (fn_bkid - PILOT_FN_FIRST >= PILOT_FN_COUNT) return 0;
    return fn_bkid < PILOT_FN_FIRST + PILOT_FN_BANK ? PILOT_FN_STILL : PILOT_FN_MOVIE;
}

static void pilot_fn_list_hook(void *self, uint32_t mode, PilotFnList *list)
{
    g_orig_fn_list(self, mode, list);
    if (!fn_ready) return;
    if (mode != PILOT_FN_STILL && mode != PILOT_FN_MOVIE) return;
    uintptr_t offset = (uintptr_t)list - g_appfw_base;
    if (mode != fn_mode() || fn_target != fn_state(APPFW_FN_TARGET) ||
        (offset != APPFW_FN_LIST_CONTROLLER && offset != APPFW_FN_LIST_VIEW)) return;
    if (pilot_fn_append_operations(list, mode, &fn_rows)) ui_log("PILOT_UI_FN Operation Customize");
}

static void fn_page(void *self, const uint32_t *cursor, const PilotFnList *list, void *out)
{
    g_orig_fn_page(self, cursor, list, out);
    if (!fn_ready) return;
    if ((uintptr_t)list != g_appfw_base + APPFW_FN_LIST_VIEW ||
        fn_state(APPFW_FN_TARGET) != fn_target) return;
    /* The three seven-row buffers are current, previous and next page. */
    for (size_t page = 0; page < 3; ++page) {
        uint32_t *p = (uint32_t *)((uint8_t *)out + 0x138 + 0x44 * page);
        uint32_t n = p[0];
        if (!fn_rows.count || n <= fn_rows.count || n > PILOT_FN_PAGE_ROWS) continue;
        uint32_t first = n - fn_rows.count;
        size_t i = 0;
        while (i < fn_rows.count && p[8 + first + i] == PILOT_FN_LOOK) ++i;
        if (i != fn_rows.count) continue;
        /* With one export, also match the original Operation Customize rows. */
        for (size_t t = 0; t < list->count && t < 8; ++t) {
            if (list->tab_ids[t] != PILOT_FN_SETUP) continue;
            const PilotFnTab *tab = &list->tabs[t];
            for (size_t j = 0; j < tab->count && j < 14; ++j) {
                const PilotFnGroup *g = &tab->groups[j];
                if (g->count != n || !pilot_fn_matches(g, &fn_rows)) continue;
                for (i = 0; i < first && p[8+i] == g->rows[i].id; ++i) {}
                if (i != first) continue;
                for (i = 0; i < fn_rows.count; ++i)
                    p[1 + first + i] = PILOT_FN_ENTRY_BASE + fn_rows.ids[i];
            }
        }
    }
}

static uint32_t fn_pick(void *ctrl, void *ev)
{
    ctrl_event_fn stock = (ctrl_event_fn)(g_appfw_base + APPFW_FN_PICK);
    if (!fn_ready || fn_state(APPFW_FN_COLUMN) != 2 ||
        fn_state(APPFW_FN_TARGET) != fn_target || !fn_mode()) return stock(ctrl, ev);
    const PilotFnList *list = (const PilotFnList *)(g_appfw_base + APPFW_FN_LIST_CONTROLLER);
    uint32_t tab = fn_state(APPFW_FN_TAB), group = fn_state(APPFW_FN_GROUP);
    uint32_t row = fn_state(APPFW_FN_ROW);
    if (tab >= 8 || tab >= list->count || group >= 14 || group >= list->tabs[tab].count)
        return 1;
    const PilotFnGroup *g = &list->tabs[tab].groups[group];
    if (row >= g->count || row >= 23) return 1;
    if (list->tab_ids[tab] == PILOT_FN_SETUP && pilot_fn_matches(g, &fn_rows) && row >= g->count - fn_rows.count) {
        PilotFnCandidate item;
        if (!pilot_fn_candidate(g, &fn_rows, row, &item) || !fn_find(item.binding, fn_mode() == PILOT_FN_MOVIE))
            return 1;
        PilotStatus rc = pilot_fn_bind_candidate(&g_fn_map, g_api->file, fn_bkid,
                                                  g, &fn_rows, row, item.binding, fn_key(item.binding));
        char msg[96];
        snprintf(msg, sizeof(msg), "PILOT_FN_BIND slot=%x row=%u id=%u status=%d",
                 fn_bkid, row, item.binding, rc);
        ui_log(msg);
        if (rc == PILOT_STATUS_OK)
            ((void (*)(void *))(g_appfw_base + APPFW_FN_PICK_CLOSE))(ctrl);
        return 1;
    }
    if (pilot_fn_assign(&g_fn_map, g_api->file, fn_bkid, (PilotFnKey){0}) != PILOT_STATUS_OK)
        return 1;
    return stock(ctrl, ev);
}

static uint32_t fn_panel_binding(unsigned mode, uint32_t cursor)
{
    if (cursor < 13 || cursor > 24) return 0;
    if (mode > 1) return 0;
    return fn_slot_handle(mode * PILOT_FN_BANK + 24 - cursor);
}

#ifdef APPFW_FN_PANEL_INIT_SLOT
typedef uint32_t (*FnCursorItem)(void *, uint32_t);
typedef void (*FnCursorSetSkip)(void *, uint32_t, uint32_t);

/* Sony moves a lone row to the bottom. Keep both rows in the same
 * physical slots for display, focus, title and confirmation. Only the
 * two empty-row tests see this override, never the actual item readers. */
static int fn_full_grid(unsigned bank)
{
    if (bank > 1) return 0;
    for (unsigned i = 0; i < PILOT_FN_BANK; ++i)
        if (fn_find(fn_slot_handle(bank * PILOT_FN_BANK + i), bank)) return 1;
    return 0;
}

static uint32_t fn_row_item(void *obj, uint32_t slot, uintptr_t getter)
{
    if (fn_ready && slot % (PILOT_FN_BANK / 2) == 0 && fn_full_grid(fn_state(APPFW_FN_MODE)))
        return 0; /* The predicate only compares against APPFW_FN_EMPTY_ITEM. */
    return ((FnCursorItem)(g_appfw_base + getter))(obj, slot);
}

static uint32_t fn_ctrl_row_item(void *ctrl, uint32_t slot)
{
    return fn_row_item(ctrl, slot, APPFW_FN_CTRL_ITEM);
}

static uint32_t fn_view_row_item(void *view, uint32_t slot)
{
    return fn_row_item(view, slot, APPFW_FN_VIEW_ITEM);
}

static uint32_t fn_restore_focus(void *cursor, unsigned bank, const uint32_t *grid,
                                 FnCursorItem item, FnCursorSetSkip set_skip)
{
    if (!fn_full_grid(bank)) return 0;
    uint32_t first = 0;
    int stock = 0;
    for (unsigned i = 0; i < PILOT_FN_BANK; ++i) {
        uint32_t key = grid[2 * i + 1];
        /* 294ea80 marks empty stock items as skipped before Pilot draws
         * its overlay. Only change this panel's cursor, never the BKID. */
        if (item(cursor, key) != APPFW_FN_EMPTY_ITEM) {
            stock = 1;
        } else if (fn_find(fn_slot_handle(bank * PILOT_FN_BANK + i), bank)) {
            set_skip(cursor, key, 0);
            if (!first) first = key;
        }
    }
    return stock ? 0 : first;
}

static uintptr_t fn_panel_init(void *ctrl, void *event)
{
    typedef uintptr_t (*init_fn)(void *, void *);
    uintptr_t result = ((init_fn)(g_appfw_base + APPFW_FN_PANEL_INIT))(ctrl, event);
    if (fn_ready) {
        void *cursor = (uint8_t *)ctrl + APPFW_293_CURSOR_OBJ_OFF;
        unsigned bank = fn_state(APPFW_FN_MODE);
        uint32_t first = fn_restore_focus(cursor, bank,
            (const uint32_t *)(g_appfw_base + APPFW_FN_PANEL_GRID),
            (FnCursorItem)(g_appfw_base + APPFW_FN_CURSOR_ITEM),
            (FnCursorSetSkip)(g_appfw_base + APPFW_FN_CURSOR_SET_SKIP));
        /* With twelve stock blanks Sony cannot choose a default. */
        if (first) {
            uint32_t current = ((uint32_t (*)(void *))(g_appfw_base + APPFW_FN_CURSOR_ID))(cursor);
            if (!fn_find(fn_panel_binding(bank, current), bank)) {
                ((void (*)(void *, uint32_t))(g_appfw_base + APPFW_FN_CURSOR_SELECT))(cursor, first);
                ((void (*)(void *))(g_appfw_base + APPFW_FN_STORE_FOCUS))(ctrl);
            }
        }
    }
    return result;
}
#endif

/* 2.00 uses a second title lookup for stills. Only the three Fn views
 * get a private copy of the display fields. The firmware caller saves
 * its view (x19) and row (x20) in the 0x22d6198 frame before this call. */
static void *fn_title(void *desc, uint32_t group, const uintptr_t *caller)
{
    if (!caller || caller[1] != g_appfw_base + APPFW_FN_TITLE_RETURN ||
        caller[0] != (uintptr_t)caller + 0x30) return desc;
    const uintptr_t *wrapper = (const uintptr_t *)caller[0];
    uintptr_t site = wrapper[1] - g_appfw_base;
    uint32_t id = 0, bank = 0;
    if (site == APPFW_FN_PHOTO_TITLE && group == PILOT_FN_LOOK &&
        fn_mode() == PILOT_FN_STILL && caller[3] < 21 &&
        fn_state(APPFW_FN_TARGET) == fn_target) {
        /* 0x29f43f4 stores previous/current/next page pointers at fp+0x98. */
        const uintptr_t *view = (const uintptr_t *)wrapper[0];
        if ((uintptr_t)view != (uintptr_t)wrapper + 0x20) return desc;
        const uint32_t *page = (const uint32_t *)view[19 + caller[3] / 7];
        uint32_t label = page[1 + caller[3] % 7];
        if (label - PILOT_FN_ENTRY_BASE < PILOT_FN_LIMIT) id = label - PILOT_FN_ENTRY_BASE;
    } else if (site == APPFW_FN_STILL_TITLE || site == APPFW_FN_MOVIE_TITLE ||
               site == APPFW_FN_PANEL_TITLE) {
        int panel = site == APPFW_FN_PANEL_TITLE;
        uint32_t cursor = ((uint32_t (*)(void *))(g_appfw_base + APPFW_FN_VIEW_CURSOR))(
            (void *)(caller[2] + (panel ? 0x2a98 : 0x1278)));
        bank = panel ? fn_state(APPFW_FN_MODE) : (cursor < 22);
        if (panel) id = fn_panel_binding(bank, cursor);
        else if (cursor >= 10 && cursor <= 33) id = fn_slot_handle(33 - cursor);
    }
    if (!fn_find(id, bank)) return desc;
    static _Thread_local uint32_t title[3];
    title[0] = title[2] = (site == APPFW_FN_PHOTO_TITLE ?
                           PILOT_FN_ENTRY_BASE : PILOT_FN_LABEL_BASE) + id;
    title[1] = ((uint32_t *)desc)[1];
    return title;
}

static uint32_t fn_panel_confirm(void *ctrl, void *ev)
{
    if (!fn_ready) return ((ctrl_event_fn)(g_appfw_base + APPFW_FN_PANEL_CONFIRM))(ctrl, ev);
    uint32_t cursor = ((uint32_t (*)(void *))(g_appfw_base + APPFW_FN_CURSOR_ID))(
        (uint8_t *)ctrl + APPFW_293_CURSOR_OBJ_OFF);
    unsigned bank = fn_state(APPFW_FN_MODE);
    uint32_t id = fn_panel_binding(bank, cursor);
    PilotUiOption *option = fn_find(id, bank);
    char msg[96];
    snprintf(msg, sizeof(msg), "PILOT_FN_PANEL cursor=%u mode=%u binding=%u",
             cursor, bank, id);
    ui_log(msg);
    if (!option) return ((ctrl_event_fn)(g_appfw_base + APPFW_FN_PANEL_CONFIRM))(ctrl, ev);
    uint32_t *item = pilot_menu_id_ptr(APPFW_FN_FOCUS);
    fn_return_item = *item;
    fn_picker = option;
    fn_prepare_choices(id, option);
    g_pilot_2a7_active = 1;
    *item = PILOT_OPT_GROUP_ID;
    uint32_t a[4] = {PILOT_OPT_SCREEN_ID}, b[4] = {PILOT_GENERIC_OPEN_SKIP};
    uint32_t c[4] = {PILOT_GENERIC_OPEN_SKIP};
    ((generic_open_fn)(g_appfw_base + APPFW_FN_PANEL_OPEN))(ctrl, a, b, c);
    return 1;
}

#include <stdlib.h>

/* Use the same native text node as Pilot Canvas. Each Fn widget owns its
 * position and selection background. Only redraw when its value changes. */
typedef struct {
    void (*ctor)(void *);
    void (*attach)(void *, void *);
    void (*position)(void *, const float *);
    void (*clip)(void *, float, float);
    void (*font)(void *, const uint32_t *, uint8_t);
    void (*draw)(void *);
    void (*visible)(void *, _Bool);
    const float *(*get_pos)(void *);
    const float *(*get_scale)(void *);
    void (*set_pos)(void *, const float *);
    void (*set_scale)(void *, const float *);
    float (*get_width)(void *);
    float (*get_height)(void *);
    void (*set_size)(void *, float, float);
    int ready;
} FnTextApi;

typedef struct {
    void *node[2];
    char caption[PILOT_FN_CAPTION_MAX + 1];
    void *host;
    float origin[2], scale[2], applied[2], width, height, expanded;
    float text_scale, margin;
} FnText;

static FnTextApi fn_text;
static FnText fn_cells[PILOT_FN_BANK + PILOT_FN_COUNT];

static void fn_text_init(void)
{
    fn_text.get_width = dlsym(RTLD_DEFAULT, "_ZNK2ux6wgtsys6Widget8getWidthEv");
    fn_text.get_height = dlsym(RTLD_DEFAULT, "_ZNK2ux6wgtsys6Widget9getHeightEv");
    fn_text.set_size = dlsym(RTLD_DEFAULT, "_ZN2ux6wgtsys6Widget7setSizeEff");
    fn_text.get_pos = dlsym(RTLD_DEFAULT, "_ZNK2ux6wgtsys6Widget11getLocalPosEv");
    fn_text.get_scale = dlsym(RTLD_DEFAULT, "_ZNK2ux6wgtsys6Widget13getLocalScaleEv");
    fn_text.set_pos = dlsym(RTLD_DEFAULT, "_ZN2ux6wgtsys6Widget11setLocalPosERKNS_4core7Vector2E");
    fn_text.set_scale = dlsym(RTLD_DEFAULT, "_ZN2ux6wgtsys6Widget13setLocalScaleERKNS_4core7Vector2E");
    fn_text.ctor = dlsym(RTLD_DEFAULT, "_ZN2ux6gfxeng19MultiLineTextSpriteC1Ev");
    fn_text.attach = dlsym(RTLD_DEFAULT, "_ZN2ux6wgtsys6Widget8initNodeERNS_6gfxeng4NodeE");
    fn_text.position = dlsym(RTLD_DEFAULT, "_ZN2ux6gfxeng7Element11setLocalPosERKNS_4core7Vector2E");
    fn_text.clip = dlsym(RTLD_DEFAULT, "_ZN2ux6gfxeng10TextSprite11setClipSizeEff");
    fn_text.font = dlsym(RTLD_DEFAULT, "_ZN2ux6gfxeng10TextSprite7setFontEPjh");
    fn_text.draw = dlsym(RTLD_DEFAULT, "_ZN2ux6gfxeng10TextSprite8drawTextEv");
    fn_text.visible = dlsym(RTLD_DEFAULT, "_ZN2ux6gfxeng7Element10setVisibleEb");
    fn_text.ready = fn_text.ctor && fn_text.attach && fn_text.position && fn_text.clip &&
                    fn_text.font && fn_text.draw && fn_text.visible;
    if (!fn_text.ready) ui_log("PILOT_FN_TEXT unavailable");
}

typedef struct {
    const uint32_t *fonts;
    float left, top, scale_x;
    unsigned layers;
} FnTypography;

/* Sony's Fn icons use a 70x60 canvas. Keep the native vertical resolution
 * and condense only labels wider than the stock FOCUS lettering. */
static FnTypography fn_typography(const char *caption)
{
    static const uint32_t large[] = {0x0207a00fu, 0x0207a000u};
    static const uint32_t normal[] = {0x0207a011u, 0x0207a000u};
    static const uint32_t compact[] = {0x0207a02fu, 0x0207a000u};
    size_t n = strlen(caption);
    unsigned size = n <= 2 ? 36 : n >= 6 ? 24 : 28;
    unsigned layers = n == 5 ? 1 : 2;
    unsigned advance = 0;
    for (const char *c = caption; *c; ++c) {
        if (strchr("I. ", *c)) advance += 6;
        else if (strchr("MW", *c)) advance += 19;
        else if (strchr("ABCDGHKNOQRUVXY", *c)) advance += 14;
        else advance += 12;
    }
    unsigned width = (advance * size + 14) / 28 + layers - 1;
    /* Keep short labels at their native size when they fit the 70px tile. */
    unsigned limit = n <= 4 ? 64 : 55;
    return (FnTypography){
        .fonts = size == 36 ? large : size == 24 ? compact : normal,
        .left = 35.f - (float)(width / 2),
        .top = (size == 36 ? 32.f : 31.f) - size / 2.f,
        .scale_x = width > limit ? 55.f / width : 1.f,
        .layers = layers,
    };
}

static int fn_display_text(FnText *cell, void *host, const char *caption)
{
    if (!fn_text.ready || !g_orig_set_string_cstr || !host) return 0;
    /* Use the unoutlined native font so the one-pixel offset pass
     * thickens the first pass without painting over it with a black edge. */
    FnTypography type = fn_typography(caption);
    unsigned layers = type.layers;
    int redraw = strcmp(cell->caption, caption);
    for (unsigned i = 0; i < layers; ++i) {
        if (!cell->node[i]) {
            cell->node[i] = calloc(1, 0x400);
            if (!cell->node[i]) return 0;
            fn_text.ctor(cell->node[i]);
        }
        void *node = cell->node[i];
        uintptr_t parent = *(uintptr_t *)((uint8_t *)node + 0x18) & ~(uintptr_t)3;
        if (parent != (uintptr_t)host + 0x100) {
            fn_text.attach(host, node);
            redraw = 1;
        }
    }
    if (!redraw) return 1;
    strcpy(cell->caption, caption);
    cell->text_scale = type.scale_x;
    /* Widget clipping happens before scaling. Reserve equal padding on
     * both sides for words whose unscaled glyphs would cross the tile. */
    cell->margin = type.left < 3.f ? 3.f - type.left : 0.f;
    if (layers == 1 && cell->node[1]) fn_text.visible(cell->node[1], 0);
    for (unsigned i = 0; i < layers; ++i) {
        void *node = cell->node[i];
        float pos[] = {type.left + cell->margin + i, type.top};
        fn_text.position(node, pos);
        fn_text.clip(node, 160.f, 44.f);
        fn_text.font(node, type.fonts, 2);
        g_orig_set_string_cstr(node, cell->caption);
        fn_text.draw(node);
        fn_text.visible(node, 1);
    }
    return 1;
}

/* Scale the icon widget, never the parent selection or the title.
 * Save the unscaled transform so repeated redraws cannot compound it. */
static void fn_fit_cell(FnText *cell, void *host, int icon, float scale_x)
{
    if (!host || !fn_text.get_pos || !fn_text.get_scale ||
        !fn_text.set_pos || !fn_text.set_scale) return;
    int active = icon || scale_x != 1.f;
    const float *scale = fn_text.get_scale(host);
    if (host != cell->host || scale[0] != cell->applied[0] || scale[1] != cell->applied[1]) {
        cell->host = NULL;
        cell->expanded = 0;
        if (!active) return;
        memcpy(cell->origin, fn_text.get_pos(host), sizeof(cell->origin));
        memcpy(cell->scale, scale, sizeof(cell->scale));
        cell->host = host;
    }
    float margin = active && !icon ? cell->margin : 0.f;
    if (fn_text.set_size && fn_text.get_width && fn_text.get_height &&
        (margin || cell->expanded)) {
        if (!cell->expanded) {
            cell->width = fn_text.get_width(host);
            cell->height = fn_text.get_height(host);
        }
        float width = cell->width + 2.f * margin;
        if (fn_text.get_width(host) != width) fn_text.set_size(host, width, cell->height);
        cell->expanded = margin;
    }
    if (!active) {
        fn_text.set_scale(host, cell->scale);
        fn_text.set_pos(host, cell->origin);
        cell->host = NULL;
        return;
    }
    float factor = icon ? 1.25f : scale_x;
    float pos[] = {
        cell->origin[0] - ((factor - 1.f) * 35.f + margin * factor) * cell->scale[0],
        cell->origin[1] + (icon ? 6.5f : 0.f) * cell->scale[1]
    };
    cell->applied[0] = cell->scale[0] * factor;
    cell->applied[1] = cell->scale[1] * (icon ? factor : 1.f);
    fn_text.set_scale(host, cell->applied);
    fn_text.set_pos(host, pos);
}

static void fn_hide_text(FnText *cell)
{
    for (unsigned i = 0; i < 2; ++i)
        if (cell->node[i]) fn_text.visible(cell->node[i], 0);
    cell->caption[0] = 0;
}

static void fn_icons(void *view, int panel, int layout)
{
    uint8_t *renderer = ((uint8_t **)view)[1];
    uint8_t *params = ((uint8_t **)view)[2];
    uint32_t bank = panel ? fn_state(APPFW_FN_MODE) : 0;
    if (!params || bank > 1) return;
    for (unsigned slot = 0; slot < (panel ? PILOT_FN_BANK : PILOT_FN_COUNT); ++slot) {
        uint32_t id = fn_slot_handle(bank * PILOT_FN_BANK + slot);
        FnText *cell = &fn_cells[(panel ? 0 : PILOT_FN_BANK) + slot];
        const PilotUiOption *e = fn_find(id, panel ? bank : slot / PILOT_FN_BANK);
        if (!layout && (!e || (!panel && e->fn_setup_rid)) && cell->caption[0]) {
            fn_hide_text(cell);
        }
        if (!e && !cell->host) continue;
        const uint32_t *grid = (const uint32_t *)(g_appfw_base +
            (panel ? APPFW_FN_PANEL_GRID : (slot < PILOT_FN_BANK ?
                APPFW_FN_STILL_GRID : APPFW_FN_MOVIE_GRID)));
        uint32_t index = grid[(slot % PILOT_FN_BANK) * (panel ? 2 : 3)];
        uint8_t *widget = *(uint8_t **)(params + index * 24 + 16);
        if (!widget) continue;
        void *host = index < *(uint64_t *)(renderer + APPFW_VIEW_WIDGET_COUNT_OFF) ?
            *(void **)(renderer + APPFW_VIEW_WIDGETS_OFF + index * 8) : NULL;
        if (layout) {
            int icon = !panel && e && e->fn_setup_rid;
            float scale_x = e && cell->caption[0] ? cell->text_scale : 1.f;
            fn_fit_cell(cell, host, icon, scale_x);
            continue;
        }
        if (!e) continue;
        uint32_t rid = e->fn_setup_rid;
        if (panel || !rid) {
            char caption[PILOT_FN_CAPTION_MAX + 1];
            if (pilot_fn_caption(caption, e) && fn_display_text(cell, host, caption)) {
                /* Setup hides its children with an empty RID. Use a 2x2
                 * image to keep the native text node visible. */
                rid = panel ? UINT32_MAX : APPFW_FN_TEXT_HOST;
            } else {
                if (cell->caption[0]) {
                    fn_hide_text(cell);
                }
                if (!rid) continue;
            }
        }
        if (panel) {
            /* 2950848 also hides the focus background for stock 4af.
             * The second grid word selects that cell's focus widget. */
            uint32_t focus_index = grid[slot * 2 + 1];
            uint8_t *focus = *(uint8_t **)(params + focus_index * 24 + 16);
            if (focus) focus[0x2c] = 1;
            *(uint32_t *)(widget + 0x30) = 6;
            *(uint32_t *)(widget + 0x34) = rid;
            widget[0x38] = 0;
        } else {
            *(uint32_t *)(widget + 0x3c) = rid;
        }
    }
}

typedef void (*fn_update_fn)(void *, uint32_t);
typedef struct {
    const uintptr_t *methods;
    void *renderer;
    void **view;
    int panel;
} FnDraw;

/* Both 2.00 presenters call renderer->update only after filling the icon
 * parameters. Forward that one call with the original renderer restored. */
static void fn_draw(FnDraw *draw, uint32_t flag)
{
    draw->view[1] = draw->renderer;
    fn_icons(draw->view, draw->panel, 0);
    ((fn_update_fn)(*(uintptr_t **)draw->renderer)[4])(draw->renderer, flag);
    /* The setup renderer repositions the image when applying its RID. */
    fn_icons(draw->view, draw->panel, 1);
}

static void fn_update(void **view, uint32_t flag, int panel)
{
    fn_update_fn update = (fn_update_fn)(g_appfw_base +
        (panel ? APPFW_FN_PANEL_UPDATE : APPFW_FN_SETUP_UPDATE));
    static const uintptr_t methods[] = { [4] = (uintptr_t)fn_draw };
    if (!fn_ready) { update(view, flag); return; }
    FnDraw draw = {methods, view[1], view, panel};
    if (draw.renderer) view[1] = &draw;
    update(view, flag);
    if (view[1] == &draw) view[1] = draw.renderer;
}

static void fn_update_panel(void **view, uint32_t flag) { fn_update(view, flag, 1); }
static void fn_update_setup(void **view, uint32_t flag) { fn_update(view, flag, 0); }
