#include "pilot_canvas_internal.h"
#include "canvas_target.h"
#include "targets/a6700_fw200.h"

static const CanvasTargetOffsets g_a6700_offsets = {
    .update_frame_got  = A6700_GOT_UPDATE_FRAME,
    .draw_fb_got       = A6700_GOT_DRAW_FB,
    .mouse_move_got    = A6700_GOT_POST_MOUSE_MOVE,
    .mouse_press_got   = A6700_GOT_POST_MOUSE_PRESS,
    .mouse_release_got = A6700_GOT_POST_MOUSE_RELEASE,
    .lcd_disp_key_got  = A6700_GOT_LV_LCD_DISP_KEY,
    .lcd_disp_key_fn   = A6700_FN_LV_LCD_DISP_KEY,
    .evf_disp_key_got  = A6700_GOT_LV_EVF_DISP_KEY,
    .evf_disp_key_fn   = A6700_FN_LV_EVF_DISP_KEY,
    .disp_mode_lcd_bss = A6700_BSS_DISP_MODE_MONITOR,
    .disp_mode_evf_bss = A6700_BSS_DISP_MODE_FINDER,
    .shutter_rcv_call  = A6700_INPUT_RECEIVE_CALL,
    .shutter_rcv_got   = A6700_INPUT_RECEIVE_GOT,
};

static const CanvasCpOffsets g_a6700_cp_offsets = {
    .opd_table_va      = A6700_CP_OPD_TABLE_VA,
    .opd_entry_stride  = A6700_CP_OPD_ENTRY_STRIDE,
    .lens_info_base_va = A6700_CP_LENS_INFO_BASE_VA,
    .wb_gain_off       = A6700_CP_WB_GAIN_OFF,
    .syncrc_geom_va    = A6700_CP_SYNCRC_GEOM_VA,
    .upm_telem_va      = A6700_CP_UPM_TELEM_VA,
    .upm_telem_len     = A6700_CP_UPM_TELEM_LEN,
};

static int a6700_probe(uintptr_t base)
{
    if (!base || !g_api || !g_api->memory_read)
        return 0;

    uintptr_t lcd_got = 0, evf_got = 0;
    if (g_api->memory_read(base + A6700_GOT_LV_LCD_DISP_KEY, &lcd_got, sizeof(lcd_got)) != PILOT_STATUS_OK)
        return 0;
    if (g_api->memory_read(base + A6700_GOT_LV_EVF_DISP_KEY, &evf_got, sizeof(evf_got)) != PILOT_STATUS_OK)
        return 0;

    return lcd_got == base + A6700_FN_LV_LCD_DISP_KEY &&
           evf_got == base + A6700_FN_LV_EVF_DISP_KEY;
}

const CanvasTarget g_canvas_target_a6700_fw200 = {
    .name = "a6700_fw200",
    .caps = CANVAS_CAP_FRAME |
            CANVAS_CAP_TOUCH |
            CANVAS_CAP_DISP |
            CANVAS_CAP_SHUTTER |
            CANVAS_CAP_CP_SENSORS |
            CANVAS_CAP_TEXT,
    .off = &g_a6700_offsets,
    .cp  = &g_a6700_cp_offsets,
    .probe = a6700_probe,
    .install_host_hooks = NULL,
};
