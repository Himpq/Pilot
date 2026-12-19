#include "../sigma_menu.c"
#include <assert.h>

static int trigger, roles[SIGMA_DIAL_ID_COUNT], writes;
int sigma_ui_get_trigger_setting(void) { return trigger; }
void sigma_ui_set_trigger_setting(int v) { trigger = v; ++writes; }
int sigma_ui_get_dial_role(int id) { return roles[id]; }
void sigma_ui_set_dial_role(int id, int v) { roles[id] = v; ++writes; }

int sigma_input_get_trigger(void) { return trigger; }
void sigma_lv_set_hidden(int hidden) { (void)hidden; }
static void key(uint32_t code)
{
    SigmaInputEvent ev = {.source = SIGMA_SRC_APP_INPUT, .words = {code, 0, 1}};
    assert(sigma_menu_handle_event(&ev, NULL));
}

static void touch(int phase, int x, int y)
{
    SigmaInputEvent ev = {.source = SIGMA_SRC_TOUCH,
        .words = {phase, x, y}};
    int close = 0;
    handle_touch_event(&ev, &close);
    assert(!close);
}

static void tap(int item)
{
    SigmaUiRect r;
    assert(control_rect(item, &r));
    int x = r.x + 12, y = r.y + 12;
    touch(SIGMA_TOUCH_DOWN, x, y);
    assert(g_menu.pressed.w == r.w);
    touch(SIGMA_TOUCH_UP, x, y);
}

int main(void)
{
    sigma_menu_init();
    assert(g_live_page_count == 2);
    g_menu.open = 1;
    roles[SIGMA_DIAL_ID_FRONT] = SIGMA_DIAL_ROLE_VALUE;
    roles[SIGMA_DIAL_ID_REAR] = SIGMA_DIAL_ROLE_NAV;
    touch(SIGMA_TOUCH_DOWN, 18, Q_LIVE_Y + 10);
    assert(g_menu.dirty && g_menu.pressed.w == Q_RAIL_W);
    static uint32_t frame[SIGMA_FB_W * SIGMA_FB_H];
    draw_focus(frame);
    assert(frame[Q_LIVE_Y * SIGMA_FB_W] == 0xFF99DDFFu);
    touch(SIGMA_TOUCH_UP, 18, Q_LIVE_Y + 10);
    assert(g_menu.view == VIEW_LIVE_FULL && !g_menu.live_focus);
    assert(!strcmp(active_live_page()->id, "sd_bench"));
    key(SIGMA_DIAL_REAR);
    assert(!strcmp(active_live_page()->id, "pilot_overview"));
    key(SIGMA_DIAL_WHEEL);
    key(SIGMA_KEY_CENTER);
    assert(g_menu.live_focus && g_menu.control == 0);
    navigate_page(-1, 0, 0, 0, 0);
    assert(g_menu.control == 3);
    draw_focus(frame);
    assert(frame[(SIGMA_CONTENT_Y + 368) * SIGMA_FB_W + SIGMA_CONTENT_X + 16] == 0xFF3399DDu);
    key(SIGMA_KEY_LEFT);
    assert(!g_menu.live_focus);
    tap(2);
    assert(g_menu.control == 2);
    SigmaUiRect button;
    assert(control_rect(3, &button));
    touch(SIGMA_TOUCH_DOWN, button.x + 4, button.y + 4);
    touch(SIGMA_TOUCH_MOVE, button.x + 40, button.y + 4);
    touch(SIGMA_TOUCH_UP, button.x + 40, button.y + 4);
    assert(g_menu.control == 2);
    navigate_page(0, 0, 0, 0, 1);
    navigate_page(1, 0, 0, 0, 0);
    assert(!g_menu.live_focus && page_controls() == &overview_controls);
    key(SIGMA_KEY_RIGHT);
    key(SIGMA_DIAL_FRONT);
    assert(g_ov.choosing);
    key(SIGMA_KEY_MENU);
    assert(!g_ov.choosing && g_menu.live_focus);
    key(SIGMA_KEY_LEFT);
    assert(!g_menu.live_focus);
    roles[SIGMA_DIAL_ID_FRONT] = SIGMA_DIAL_ROLE_NAV;
    for (int row = 0; row < OV_COUNT; ++row) {
        int before = writes;
        tap(row);
        assert(g_ov.choosing && g_menu.control == 0);
        assert(overview_list_y() + overview_count(NULL) * OV_H <= SIGMA_FB_H);
        navigate_page(0, 0, -1, 0, 0);
        assert(g_menu.control == overview_count(NULL) - 1);
        navigate_page(0, 0, 0, 0, 1);
        assert(!g_ov.choosing && !overview_value(row) && writes == before);
        tap(row);
        tap(1);
        assert(!g_ov.choosing && overview_value(row) == 1);
        before = writes;
        navigate_page(0, 0, 0, 1, 0);
        navigate_page(0, 0, 0, 1, 0);
        assert(!g_ov.choosing && writes == before && overview_value(row) == 1);
        navigate_page(0, 1, 0, 0, 0);
        navigate_page(-1, 0, 0, 0, 0);
        assert(overview_value(row) == 1);
        navigate_page(0, 0, 0, 1, 0);
        assert(!overview_value(row));
    }
    navigate_page(0, -1, 0, 0, 0);
    assert(!g_menu.live_focus);
    navigate_page(0, 0, 0, 0, 1);
    assert(g_menu.view == VIEW_QUICK_PILOT);
    SigmaUiPageV2 old = k_overview_page;
    old.struct_size = offsetof(SigmaUiPageV2, controls);
    assert(sigma_ui_register_page_v2(&old));
    assert(!page_controls());
    puts("navigation, touch, SD, overview, V2 compatibility OK");
}
