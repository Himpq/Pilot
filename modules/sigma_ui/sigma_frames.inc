/* Only the menu worker accesses frame identity and timing. */
static struct {
    unsigned epoch;
    int valid, rail, depth, scroll, choices;
    PilotUiOption *options, *picker;
} last_frame;

static struct {
    unsigned frames, warm, picker, failed, paint_ms, convert_ms, max_ms;
} nav_stats;

static PilotUiOption *current_picker(PilotUiOption *opts, size_t n)
{
    int row = g_menu.picker_opt_row;
    return g_menu.picker_open && opts && row >= 0 && (size_t)row < n ? opts + row : NULL;
}

static int same_quick_page(unsigned epoch)
{
    if (!last_frame.valid || last_frame.epoch != epoch || g_menu.view != VIEW_QUICK_PILOT ||
        last_frame.rail != g_menu.rail_idx || last_frame.depth != g_menu.sub_depth)
        return 0;
    PilotUiOption *opts;
    size_t n;
    active_options(&opts, &n, NULL);
    if (last_frame.options != opts || !opts) return 0;
    PilotUiOption *picker = current_picker(opts, n);
    if (g_menu.picker_open && !picker) return 0;
    int scroll = picker ? g_menu.picker_scroll_px : g_menu.opt_scroll_px;
    int row_h = picker ? P_ROW_H : Q_OPT_ROW_H;
    return last_frame.picker == picker && last_frame.choices == picker_choice_count(picker)
        && abs_val(last_frame.scroll - scroll) <= row_h;
}

static void remember_frame(unsigned epoch)
{
    last_frame.valid = g_menu.view == VIEW_QUICK_PILOT;
    if (!last_frame.valid) return;
    size_t n;
    active_options(&last_frame.options, &n, NULL);
    last_frame.epoch = epoch;
    last_frame.rail = g_menu.rail_idx;
    last_frame.depth = g_menu.sub_depth;
    last_frame.picker = current_picker(last_frame.options, n);
    last_frame.choices = picker_choice_count(last_frame.picker);
    last_frame.scroll = last_frame.picker ? g_menu.picker_scroll_px : g_menu.opt_scroll_px;
}

static void account_frame(uint64_t start, uint64_t painted, uint64_t end)
{
    ++nav_stats.frames;
    nav_stats.paint_ms += (unsigned)(painted - start);
    nav_stats.convert_ms += (unsigned)(end - painted);
    if (end - start > nav_stats.max_ms) nav_stats.max_ms = (unsigned)(end - start);
}

static void report_frames(void)
{
    if (!g_api || !g_api->mlog || !g_api->mlog->print) return;
    char msg[192];
    snprintf(msg, sizeof(msg),
             "SIGMA_NAV frames=%u warm=%u picker=%u paint_total_ms=%u convert_total_ms=%u max_ms=%u failed=%u",
             nav_stats.frames, nav_stats.warm, nav_stats.picker, nav_stats.paint_ms,
             nav_stats.convert_ms, nav_stats.max_ms, nav_stats.failed);
    g_api->mlog->print(g_api->mlog, msg);
}
