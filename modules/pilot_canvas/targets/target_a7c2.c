/* A7C II 2.01 (ILCE-7CM2) LiveView target definition.
 *
 * Matches the A6700 architecture: pilot_menu_ui_a7c2.so owns the
 * scr0132_0001/0002 presenter vtable hooks and dormant view_string slot 43
 * host adapter, calling pilot_canvas_attach_v2(widget, is_evf).
 * Therefore install_host_hooks is NULL here. */

#include "pilot_canvas_internal.h"
#include "canvas_target.h"
#include "targets/a7c2_fw201.h"

static const CanvasTargetOffsets g_a7c2_offsets = {
    .update_frame_got  = LV_UPDATE_FRAME,
    .draw_fb_got       = LV_DRAW_FB,
    .mouse_move_got    = LV_TOUCH_MOVE,
    .mouse_press_got   = LV_TOUCH_PRESS,
    .mouse_release_got = LV_TOUCH_RELEASE,
};

static const CanvasCpOffsets g_a7c2_cp_offsets = {
    .opd_table_va      = A7C2_CP_OPD_TABLE_VA,
    .opd_entry_stride  = A7C2_CP_OPD_ENTRY_STRIDE,
    .lens_info_base_va = A7C2_CP_LENS_INFO_BASE_VA,
    .wb_gain_off       = A7C2_CP_WB_GAIN_OFF,
    .syncrc_geom_va    = A7C2_CP_SYNCRC_GEOM_VA,
    .upm_telem_va      = A7C2_CP_UPM_TELEM_VA,
    .upm_telem_len     = A7C2_CP_UPM_TELEM_LEN,
};

static int a7c2_read_ptr(uintptr_t addr, uintptr_t *out)
{
    if (!g_api || !g_api->memory_read)
        return 0;
    return g_api->memory_read(addr, out, sizeof(*out)) == PILOT_STATUS_OK;
}

static int a7c2_locate_cb(struct dl_phdr_info *info, size_t size, void *arg)
{
    (void)size;
    if (!info->dlpi_name)
        return 0;
    const char *name = strrchr(info->dlpi_name, '/');
    if (strcmp(name ? name + 1 : info->dlpi_name, "appFw.so") != 0)
        return 0;

    unsigned found = 0;
    for (unsigned i = 0; i < info->dlpi_phnum; ++i) {
        const ElfW(Phdr) *p = &info->dlpi_phdr[i];
        if (p->p_type != PT_LOAD || !(p->p_flags & PF_R))
            continue;
        /* Pilot extends the executable segment inside the original file gap. */
        if (!p->p_vaddr && !p->p_offset && (p->p_flags & PF_X) &&
            p->p_filesz >= 0x51a6cffu && p->p_filesz <= 0x51a7718u &&
            p->p_memsz >= p->p_filesz && p->p_memsz <= 0x51b7718u)
            found |= 1u;
        if (p->p_vaddr == 0x51b7718u && p->p_memsz == 0x46ea5b8u)
            found |= 2u;
    }
    *(unsigned *)arg = found;
    return 1;
}

static int a7c2_probe(uintptr_t base)
{
    if (!base)
        return 0;

    unsigned mask = 0;
    dl_iterate_phdr(a7c2_locate_cb, &mask);
    if (mask != 3u)
        return 0;

    uintptr_t mget = 0, pget = 0, sdraw = 0;
    if (!a7c2_read_ptr(base + LV_VIEW_VT + 0x30u, &mget) ||
        !a7c2_read_ptr(base + LV_STRING_VT + 0x140u, &pget) ||
        !a7c2_read_ptr(base + LV_STRING_VT + 0x150u, &sdraw))
        return 0;

    return (mget == base + LV_MODEL_GET) &&
           (pget == base + LV_PARAM_GET) &&
           (sdraw == base + LV_STRING_DRAW);
}

const CanvasTarget g_canvas_target_a7c2_fw201 = {
    .name = "a7c2_fw201",
    /* Frame hook, CP sensors (OPD/lens/UPM/GEOM), and 3-GOT touch router enabled.
     * DISP, shutter, and TextRM stay disabled. Host vtable ownership lives in
     * pilot_menu_ui_a7c2.so, matching A6700. */
    .caps = CANVAS_CAP_FRAME | CANVAS_CAP_CP_SENSORS | CANVAS_CAP_TOUCH,
    .off = &g_a7c2_offsets,
    .cp  = &g_a7c2_cp_offsets,
    .probe = a7c2_probe,
    .install_host_hooks = NULL,
};
