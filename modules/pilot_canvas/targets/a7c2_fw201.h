#ifndef CANVAS_A7C2_FW201_H
#define CANVAS_A7C2_FW201_H
/* ILCE-7CM2 2.01. Offsets relative to appFw.so. Layout indices are
 * candidates until the live view_string type and parameter link agree. */
#define LV_VIEW_POOL 0x6d66c30u
#define LV_VIEW_STEP 0x18db88u
#define LV_VIEW_TABLE 0x758b5f8u
#define LV_VIEW_SLOTS 5u
#define LV_VIEW_VT 0x58dbf28u
#define LV_MODEL_GET 0x17b388cu
#define LV_MODEL 0x10u
#define LV_ENTRY_SIZE 0x10u
#define LV_WIDGETS 0x3ec8u
#define LV_STRING_VT 0x58ea050u
#define LV_PARAM_GET 0x1827000u
#define LV_STRING_DRAW 0x1827f8cu
#define LV_STRING_PARAM 0x1d8u
#define LV_RECORD_SIZE 0x34u
#define LV_RECORD_INDEX 0x26u
#define LV_UPDATE_FRAME 0x5bc21b0u
#define LV_DRAW_FB 0x5bc2370u
#define LV_TOUCH_MOVE 0x5bc21f8u
#define LV_TOUCH_PRESS 0x5bc2ac8u
#define LV_TOUCH_RELEASE 0x5bc20b8u
typedef struct {
    unsigned slot, update, view, model, layout[2], count, candidate, host_index;
} LvBinding;
static const LvBinding lv_bindings[] = {
    {0x5afbc18,0x1d2f3d4,0x250,0x258,{0x400fee0,0x40171d8},565,556,43},
    {0x5b03db0,0x1dbf374,0x198,0x1a0,{0x3f26eb8,0x3f2bcb8},383,263,43}
};

/* CP RAM live sensor addresses (A7C II 2.01 cpapp-b.bin static-matched vs A6700 2.00):
 *   OPD table:      5/5 movw/movt matches (+0x9B3A0, also in A7C2_CP_NOTES.md)
 *   Lens info base: 16 votes across 121 exact refs (+0x9B2F8, pre_ok=True)
 *   SyncRCCalc geom:26 votes in 0x4000 window (+0x9B1F0)
 *   UPM telemetry:  7 votes across 31 exact refs (+0x306A8, pre_ok=True)
 * Pending live read verification on hardware before enabling CANVAS_CAP_CP_SENSORS. */
#define A7C2_CP_OPD_TABLE_VA          0x01651738ull
#define A7C2_CP_OPD_ENTRY_STRIDE      0x70u
#define A7C2_CP_LENS_INFO_BASE_VA     0x0173FC90ull
#define A7C2_CP_WB_GAIN_OFF           0x334u
#define A7C2_CP_SYNCRC_GEOM_VA        0x017316CCull /* 0x01731680 + 0x4C: 2342x1562 -> 1024x682 */
#define A7C2_CP_UPM_TELEM_VA          0x011F700Cull
#define A7C2_CP_UPM_TELEM_LEN         0x240u

#endif
