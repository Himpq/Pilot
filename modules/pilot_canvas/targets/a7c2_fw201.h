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
#endif
