#ifndef PILOT_CANVAS_TARGET_H
#define PILOT_CANVAS_TARGET_H

#include <stdint.h>

/* Capability flags for the active camera target. Features without their flag
 * stay disabled instead of patching unverified offsets. */
enum {
    CANVAS_CAP_FRAME      = 1u << 0, /* updateFrame / drawFramebuffer GOTs */
    CANVAS_CAP_TOUCH      = 1u << 1, /* postMouseMove/Press/Release GOTs */
    CANVAS_CAP_DISP       = 1u << 2, /* LCD/EVF DISP key GOTs + BSS mode */
    CANVAS_CAP_SHUTTER    = 1u << 3, /* osal_rcv_msg_tmo shutter observer */
    CANVAS_CAP_CP_SENSORS = 1u << 4, /* CP RAM OPD/focal/telemetry DMA */
    CANVAS_CAP_TEXT       = 1u << 5  /* independent MultiLineTextSprite slots */
};

typedef struct {
    uintptr_t update_frame_got;
    uintptr_t draw_fb_got;
    uintptr_t mouse_move_got;
    uintptr_t mouse_press_got;
    uintptr_t mouse_release_got;
    uintptr_t lcd_disp_key_got;
    uintptr_t lcd_disp_key_fn;
    uintptr_t evf_disp_key_got;
    uintptr_t evf_disp_key_fn;
    uintptr_t disp_mode_lcd_bss;
    uintptr_t disp_mode_evf_bss;
    uintptr_t shutter_rcv_call;
    uintptr_t shutter_rcv_got;
} CanvasTargetOffsets;

typedef struct {
    uintptr_t opd_table_va;
    uint32_t  opd_entry_stride;
    uintptr_t lens_info_base_va;
    uint32_t  wb_gain_off;
    uintptr_t syncrc_geom_va;
    uintptr_t upm_telem_va;
    uint32_t  upm_telem_len;
} CanvasCpOffsets;

typedef struct CanvasTarget {
    const char *name;
    uint32_t caps;
    const CanvasTargetOffsets *off;
    const CanvasCpOffsets *cp;

    /* Returns non-zero when appFw.so matches this target profile. */
    int (*probe)(uintptr_t appfw_base);

    /* Optional host hook installer:
     * - A6700: NULL (menu_ui calls pilot_canvas_attach_v2 directly).
     * - A7C2:  patches scr0132_0001/0002 presenter update slots after verifying
     *          they have not already been taken over. */
    int (*install_host_hooks)(void);
} CanvasTarget;

/* Probes and selects the runtime camera target. Safe to call multiple times. */
const CanvasTarget *canvas_target_init(void);

/* Returns the active target (or a safe empty fallback if not initialized). */
const CanvasTarget *canvas_target_get(void);

/* Individual target descriptors. */
extern const CanvasTarget g_canvas_target_a6700_fw200;
extern const CanvasTarget g_canvas_target_a7c2_fw201;

#endif
