/* SPDX-License-Identifier: MIT */
#include "../pilot_menu_ui.c"
#include <assert.h>

_Static_assert(sizeof(PilotUiOption) == 56, "v1 option stride on 64-bit targets");
_Static_assert(offsetof(PilotUiOption, on_change) == 40, "v1 callback offset");

static void changed(PilotUiOption *o, void *user)
{
    *(int *)user = o->value;
}

static PilotStatus read_status;
static uintptr_t fail_offset;
static unsigned panel_patches;

static PilotStatus read_map(const PilotFileApi *file, const char *name, void *buf,
                            size_t capacity, size_t *length)
{
    (void)file; (void)name; (void)buf; (void)capacity;
    *length = 0;
    return read_status;
}

static PilotStatus read_template(uintptr_t addr, void *out, size_t length)
{
    memset(out, 0, length);
    if (addr == g_appfw_base + APPFW_GOT_ISNAV_TABLE)
        *(uintptr_t *)out = g_appfw_base + APPFW_ACCESSOR_VTABLE_OFF;
    if (addr == g_appfw_base + APPFW_ACCESSOR_VTABLE_OFF) {
        uintptr_t *vt = (uintptr_t *)out + APPFW_ACCESSOR_HEADER_QWS;
        vt[APPFW_ACC_SLOT_FN_LIST] = g_appfw_base + APPFW_FN_LIST_OFF;
        vt[APPFW_FN_PAGE_SLOT] = g_appfw_base + APPFW_FN_PAGE_LAST;
    }
    return PILOT_STATUS_OK;
}

static PilotStatus patch_slot(uintptr_t addr, const void *expected, const void *value, size_t len)
{
    (void)expected; (void)value; (void)len;
    if (addr == g_appfw_base + APPFW_FN_PANEL_CONFIRM_GOT) ++panel_patches;
    return addr == g_appfw_base + fail_offset ? PILOT_STATUS_CONFLICT : PILOT_STATUS_OK;
}

static uint32_t stock_confirm(void *ctrl, void *ev)
{
    assert(!ctrl && !ev);
    return 42;
}

static void test_install(void)
{
    const PilotFileApi file = {.read_bytes = read_map};
    const PilotApi api = {.file = &file, .memory_read = read_template, .memory_patch = patch_slot};
    g_api = &api;
    g_appfw_base = (uintptr_t)stock_confirm - APPFW_FN_PANEL_CONFIRM;
    read_status = PILOT_STATUS_IO;
    assert(install_pilot_option_2a7() && !fn_ready && !panel_patches);
    read_status = PILOT_STATUS_OK; /* truncated file */
    assert(install_pilot_option_2a7() && !fn_ready && !panel_patches);
    read_status = PILOT_STATUS_NOT_FOUND;
    fail_offset = APPFW_FN_SLOT_CONFIRM_GOT;
    assert(install_pilot_option_2a7() && !fn_ready && panel_patches == 1);
    assert(fn_panel_confirm(NULL, NULL) == 42);
    fail_offset = APPFW_GOT_2A7_CONFIRM;
    assert(!install_pilot_option_2a7() && !fn_ready && panel_patches == 2);
    assert(fn_panel_confirm(NULL, NULL) == 42);
    fail_offset = 0;
    assert(install_pilot_option_2a7() && fn_ready && panel_patches == 3);
    g_api = NULL;
    g_appfw_base = 0;
}

static void test_language(void)
{
    const char *en[] = {"Off", "On"}, *zh[] = {"关闭", "开启"};
    PilotUiOption opt = {.label = "Mode", .kind = PILOT_UI_OPT_ENUM, .choices = en,
                         .choice_count = 2, .on_change = changed, .fn_id = 1};
    PilotUiOption root[] = {{.kind = PILOT_UI_OPT_ACTION},
                            {.kind = PILOT_UI_OPT_SUBMENU, .sub_options = &opt, .sub_count = 1}};
    PilotUiOptionText leaf = {.label = "模式", .choices = zh};
    PilotUiOptionText items[2] = {[1] = {.sub_texts = &leaf, .sub_text_count = 1}};
    PilotUiLangTexts langs[] = {{"zh", items, 2}, {"en", NULL, 0}};
    PilotUiMenuSpec spec = {.struct_size = sizeof(spec), .options = root, .option_count = 2,
                            .langs = langs, .lang_count = 2};
    assert(!pilot_ui_register_menu_v2("mode.so", &spec));
    uint32_t id = g_fn_count;
    g_menu_lang = PILOT_LANG_ZH;
    fn_prepare_choices(id, &opt);
    assert(!strcmp(g_opt_title_string, "模式") && !strcmp(g_opt_choice_strings[1], "开启"));
    g_menu_lang = PILOT_LANG_EN;
    fn_prepare_choices(id, &opt);
    assert(!strcmp(g_opt_title_string, "Mode") && !strcmp(g_opt_choice_strings[1], "On"));
    opt.label = "显示监视器";
    opt.choices = zh;
    opt.fn_format = PILOT_FN_FORMAT_MONITOR;
    spec.langs = NULL;
    spec.lang_count = 0;
    assert(!pilot_ui_register_menu_v2("pilot_canvas.so", &spec));
    fn_prepare_choices(g_fn_count, &opt);
    assert(!strcmp(g_opt_title_string, "Monitor") && !strcmp(g_opt_choice_strings[0], "Off"));
}

typedef struct { float pos[2], scale[2]; } TestWidget;
static const float *get_pos(void *p) { return ((TestWidget *)p)->pos; }
static const float *get_scale(void *p) { return ((TestWidget *)p)->scale; }
static void set_pos(void *p, const float *v) { memcpy(((TestWidget *)p)->pos, v, sizeof(float)*2); }
static void set_scale(void *p, const float *v) { memcpy(((TestWidget *)p)->scale, v, sizeof(float)*2); }

static void test_cell_layout(void)
{
    fn_text = (FnTextApi){.get_pos = get_pos, .get_scale = get_scale,
                          .set_pos = set_pos, .set_scale = set_scale};
    FnText cell = {0};
    const TestWidget stock = {{50, 70}, {1, 1}};
    for (int panel = 0; panel <= 1; ++panel) {
        TestWidget widget = stock;
        fn_fit_cell(&cell, &widget, panel, 1);
        TestWidget first = widget;
        assert(first.scale[0] > 1 && first.scale[1] > 1);
        for (int i = 0; i < 12; ++i) fn_fit_cell(&cell, &widget, panel, 1);
        assert(!memcmp(&widget, &first, sizeof(widget)));
        fn_fit_cell(&cell, &widget, panel, 0);
        assert(!memcmp(&widget, &stock, sizeof(widget)));
    }
    fn_text = (FnTextApi){0};
}

int main(void)
{
    test_cell_layout();
    int applied = -1;
    PilotUiOption toggle = {.label = "Monitor", .kind = PILOT_UI_OPT_BOOL,
                            .on_change = changed, .user = &applied};
    toggle.fn_id = 43;
    toggle.fn_modes = PILOT_FN_VIDEO_ONLY;
    PilotUiOption root[] = {
        {.kind = PILOT_UI_OPT_ACTION, .action_text = "Run"},
        {.kind = PILOT_UI_OPT_SUBMENU, .sub_options = &toggle, .sub_count = 1},
    };
    PilotUiMenuSpec spec = {.struct_size = sizeof(spec), .options = root, .option_count = 2};
    g_mod_count = 2;
    strcpy(g_mod_names[0], "a.so");
    strcpy(g_mod_names[1], "b.so");
    g_mod_enabled[0] = g_mod_enabled[1] = 1;
    g_fn_map.slots[0] = (PilotFnKey){"b.so", 43};
    g_fn_map.slots[12] = (PilotFnKey){"a.so", 43};
    assert(!pilot_ui_register_menu_v1("a.so", &spec));
    assert(!fn_find(fn_slot_handle(12), 1));
    assert(!pilot_ui_register_menu("a.so", &spec));
    assert(fn_find(fn_slot_handle(12), 1) == &toggle);
    assert(!pilot_ui_register_menu_v2("a.so", &spec));
    PilotUiOption other = toggle;
    other.fn_modes = PILOT_FN_PHOTO_ONLY;
    PilotUiMenuSpec b = {.struct_size = sizeof(b), .options = &other, .option_count = 1};
    assert(!pilot_ui_register_menu_v2("b.so", &b));
    assert(fn_find(fn_slot_handle(0), 0) == &other);
    assert(fn_find(fn_slot_handle(12), 1) == &toggle);
    assert(fn_slot_handle(0) != fn_slot_handle(12));
    assert(!pilot_ui_register_menu_v1("b.so", &b));
    assert(!fn_find(fn_slot_handle(0), 0));
    PilotUiOption duplicate[] = {toggle, toggle};
    PilotUiMenuSpec invalid = spec;
    invalid.options = duplicate;
    assert(pilot_ui_register_menu_v2("a.so", &invalid) == PILOT_STATUS_CONFLICT);
    assert(!fn_find(fn_slot_handle(12), 0) && fn_find(fn_slot_handle(12), 1) == &toggle);
    fn_bkid = PILOT_FN_FIRST;
    fn_collect();
    assert(!fn_rows.count);
    fn_bkid += PILOT_FN_BANK;
    fn_collect();
    assert(fn_rows.count == 1 && fn_key(fn_rows.ids[0]).id == 43);
    char caption[6];
    assert(pilot_apply_choice(fn_find(fn_slot_handle(12), 1), 0) && applied == 1);
    assert(pilot_fn_caption(caption, &toggle) && !strcmp(caption, "ON"));
    assert(pilot_apply_choice(&toggle, 1) && !applied);
    assert(pilot_fn_caption(caption, &toggle) && !strcmp(caption, "OFF"));
    g_mod_enabled[0] = 0;
    assert(!fn_find(fn_slot_handle(12), 1));
    fn_collect();
    assert(!fn_rows.count);
    g_mod_enabled[0] = 1;
    assert(fn_find(fn_slot_handle(12), 1) == &toggle);
    /* Overflow must keep the same IDs even if the loader order changes. */
    PilotUiOption more[6];
    for (unsigned i = 0; i < 6; ++i) {
        more[i] = toggle;
        more[i].fn_id = 50 - i;
        more[i].fn_modes = 0;
    }
    PilotUiMenuSpec second = {.struct_size = sizeof(second), .options = more, .option_count = 6};
    assert(!pilot_ui_register_menu_v2("b.so", &second));
    fn_collect();
    assert(fn_rows.count == 5 && fn_key(fn_rows.ids[0]).id == 43 && fn_key(fn_rows.ids[4]).id == 48);
    strcpy(g_mod_names[0], "b.so");
    strcpy(g_mod_names[1], "a.so");
    fn_collect();
    assert(fn_rows.count == 5 && fn_key(fn_rows.ids[0]).id == 43 && fn_key(fn_rows.ids[4]).id == 48);
    fn_bkid = PILOT_FN_FIRST;
    fn_collect();
    assert(fn_rows.count == 6 && fn_key(fn_rows.ids[0]).id == 45 && fn_key(fn_rows.ids[5]).id == 50);
    /* Simulate a restart with the same card and reversed registration order. */
    g_fn_count = g_opt_registry_count = 0;
    memset(g_fn_registry, 0, sizeof(g_fn_registry));
    memset(g_opt_registry, 0, sizeof(g_opt_registry));
    assert(!pilot_ui_register_menu_v2("b.so", &b));
    assert(!fn_slot_handle(12));
    assert(!pilot_ui_register_menu_v2("a.so", &spec));
    assert(fn_find(fn_slot_handle(12), 1) == &toggle);
    assert(fn_find(fn_slot_handle(0), 0) == &other);
    toggle.fn_id = 0;
    assert(!pilot_ui_register_menu_v2("a.so", &spec));
    assert(!fn_find(fn_slot_handle(12), 1));
    test_language();
    test_install();
    return 0;
}
