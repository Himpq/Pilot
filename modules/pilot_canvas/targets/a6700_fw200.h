#ifndef CANVAS_A6700_FW200_H
#define CANVAS_A6700_FW200_H

/* ILCE-6700 2.00 offsets relative to appFw.so. */

/* Frame / draw flush hooks (WidgetSystem::updateFrame, GraphicsEngine::drawFramebuffer) */
#define A6700_GOT_UPDATE_FRAME        0x4F20060ull
#define A6700_GOT_DRAW_FB             0x4F20228ull

/* Touch router GOTs (WidgetSystem::postMouse*) */
#define A6700_GOT_POST_MOUSE_MOVE     0x4F200A8ull
#define A6700_GOT_POST_MOUSE_PRESS    0x4F208D0ull
#define A6700_GOT_POST_MOUSE_RELEASE  0x4F1FF70ull

/* DISP key handler GOTs & original functions */
#define A6700_GOT_LV_LCD_DISP_KEY     0x4E8C730ull
#define A6700_FN_LV_LCD_DISP_KEY      0x2932B5Cull
#define A6700_GOT_LV_EVF_DISP_KEY     0x4EE6348ull
#define A6700_FN_LV_EVF_DISP_KEY      0x2942B5Cull

/* Live DISP mode .bss offsets:
 *   0x2F81B68 -> 0x8D3D968: PRM_disp_mode_shoot_monitor (0..5)
 *   0x2F81B90 -> 0x8D3D97C: PRM_disp_mode_shoot_finder  (0..3) */
#define A6700_BSS_DISP_MODE_MONITOR   0x8D3D968ull
#define A6700_BSS_DISP_MODE_FINDER    0x8D3D97Cull

/* Physical shutter observer (osal_rcv_msg_tmo) */
#define A6700_INPUT_RECEIVE_CALL      0x0190C5E0ull
#define A6700_INPUT_RECEIVE_GOT       0x04F1FB78ull

/* CP RAM live sensor addresses (A6700 2.00) */
#define A6700_CP_OPD_TABLE_VA         0x015B6398ull
#define A6700_CP_OPD_ENTRY_STRIDE     0x70u
#define A6700_CP_LENS_INFO_BASE_VA    0x016A4998ull
#define A6700_CP_WB_GAIN_OFF          0x334u
#define A6700_CP_SYNCRC_GEOM_VA       0x01696490ull
#define A6700_CP_UPM_TELEM_VA         0x011C6964ull
#define A6700_CP_UPM_TELEM_LEN        0x240u

#endif
