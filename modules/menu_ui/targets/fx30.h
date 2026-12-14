/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: MIT
 * Pilot: https://github.com/Himpq/Pilot
 * Research: https://github.com/Himpq/FireHydrant (see Pilot NOTICE.md)
 */
/* Sony ILME-FX30 (Ver. 6.01) appFw.so offsets for pilot_menu_ui.
 * Included by pilot_menu_ui.c before all .inc components. */
#ifndef PILOT_MENU_UI_TARGET_FX30_H
#define PILOT_MENU_UI_TARGET_FX30_H

/* Screen & menu group IDs */
#define PILOT_GROUP_ID 0x4B7u
#define PILOT_MAIN_MENU_SCREEN_ID 0x275u
#define PILOT_LIST_SCREEN_ID 0x277u
#define PILOT_DETAIL_SCREEN_ID 0x1A8u
#define DETAIL_DIM_FLAG_OFF 0x6ECu
#define SCREEN_NONE 0x407u

/* Main menu table & non-setting descriptor array */
#define APPFW_GOT_MENU_TABLE 0x4759AD0ull
#define APPFW_MENU_TABLE_OFF 0x3D27E88ull
#define APPFW_MENU_TABLE_SIZE 0xF9C8ull
#define APPFW_CUSTOM_GROUP_OFF 0xC248ull
#define APPFW_CUSTOM_SLOT12_OFF 0xC378ull
#define APPFW_CUSTOM_STOCK_COUNT 12u

#define APPFW_STOCK_DESC_293_OFF 0x43A86B0ull
#define APPFW_STOCK_ITEM_DESC_OFF 0x43A5F40ull
#define APPFW_DESC_SIZE 0x50ull
#define APPFW_DESC_COUNT_OFF 0x44ull
#define APPFW_ITEM_ENTRY_SIZE 0x10ull
#define APPFW_ITEM_DESC_SIZE 0xA0ull
#define APPFW_ITEM_DESC_VIS_OFF 0x50ull
#define APPFW_VISIBILITY_OK_OFF 0x1E34708ull
#define APPFW_GOT_NONSETTING_ARRAY 0x47543B0ull
#define APPFW_NONSETTING_ARRAY_OFF 0x48123D0ull
#define APPFW_NONSETTING_ARRAY_COUNT 0x4F6u

/* Page table & screen layouts */
#define APPFW_GOT_PAGE_TABLE 0x46FA2E8ull
#define APPFW_PAGE_TABLE_OFF 0x3D37850ull
#define APPFW_PAGE_ENTRY_SIZE 0x58ull
#define APPFW_PAGE_STOCK_COUNT 0x407u

#define APPFW_GOT_LAYOUT_1C3 0x47C2270ull
#define APPFW_LAYOUT_1C3_OFF 0x44F5938ull
#define APPFW_LAYOUT_1C3_ITEMS 14u

#define APPFW_GOT_CTRL_ITEMS_1C3 0x477A688ull
#define APPFW_CTRL_ITEMS_1C3_OFF 0x42ADCE8ull
#define APPFW_CTRL_ITEM_SIZE 0x28ull

#define APPFW_GOT_LAYOUT_293 0x4714E28ull
#define APPFW_LAYOUT_293_OFF 0x44D14A0ull
#define APPFW_LAYOUT_293_ITEMS 20u

#define APPFW_LAYOUT_ITEM_SIZE 0x58ull

/* Detail screen (0x1A8) text & toggle layout slot indices */
#define DETAIL_TEXT_LAYOUT_INDICES { \
    7u,  /* No2_bodyinformation */ \
    11u, /* No3_versionbody */ \
    6u,  /* No4_updateversioninformation */ \
    5u,  /* No5_updateversion */ \
}
#define DETAIL_UPDATE_BG_IDX 9u
#define DETAIL_OK_IDX 10u
#define DETAIL_UPDATE_LBL_IDX 13u

/* View & controller factories */
#define APPFW_VIEW_FACTORY_1C3_OFF 0x216C2BCull
#define APPFW_CTRL_FACTORY_1C3_OFF 0x1F85C88ull
#define APPFW_VIEW_FACTORY_293_OFF 0x212F288ull
#define APPFW_CTRL_FACTORY_293_OFF 0x20067E4ull

/* scr7001_1004 (0x277) button-handler GOTs & navigation primitives */
#define APPFW_GOT_BTN_CONFIRM 0x4799DC0ull /* -> 0x259b274 (slot 0x2f0) */
#define APPFW_GOT_BTN_RIGHT   0x473EE48ull /* -> 0x259b568 (slot 0x1d0, cursor_next) */
#define APPFW_GOT_BTN_LEFT    0x4793950ull /* -> 0x259b4d0 (slot 0x170, cursor_prev) */
#define APPFW_GOT_BTN_BACK    0x47515F0ull /* -> 0x18981fc (slot 0x230, LEFT ev=0x6000f) */
#define APPFW_GOT_BTN_BACK2   0x473E4A8ull /* -> 0x259b438 (slot 0x350, MENU -> generic_open(0x2e0)) */
#define APPFW_GOT_BTN_BACK3   0x47380F0ull /* -> 0x18981ac (slot 0xbe8, touch back ev=0x60003) */
#define APPFW_GOT_1C3_CONFIRM 0x47145A0ull
#define APPFW_293_GET_FOCUSED_ITEM_OFF 0x259B0D0ull
#define APPFW_GET_CUR_GROUP_OFF 0x29338E8ull
#define APPFW_GET_SEL_ROW_OFF 0x2933938ull
#define APPFW_GET_CUR_ITEM_OFF 0x2933988ull
#define APPFW_MENU_ITEM_IS_NAVIGABLE_OFF 0x1DCB42Cull
#define APPFW_MENU_ITEM_OPEN_OFF 0x1DCB4BCull
#define APPFW_MENU_ITEM_RESOLVE_SCREEN_OFF 0x1DCAF48ull
#define APPFW_293_GENERIC_OPEN_OFF 0x259B0E8ull
#define PILOT_GENERIC_OPEN_SKIP 0x407u
#define APPFW_293_CURSOR_OBJ_OFF 0x10F60ull
#define APPFW_CURSOR_NEXT_OFF 0x1C951F0ull
#define APPFW_CURSOR_PREV_OFF 0x1C95158ull
#define APPFW_CURSOR_IDX_OFF 328ull
#define APPFW_CURSOR_COUNT_OFF 336ull
#define APPFW_GOT_ISNAV_TABLE 0x470CC70ull

/* Controller lifecycle hooks (pilot_ui_navigation.inc) */
#define APPFW_293_ON_ENTER_OFF 0x259B69Cull
#define APPFW_CURSOR_FOCUS_ITEM_OFF 0x1C95338ull
#define APPFW_CURSOR_GET_INDEX_OFF 0x1C92DD0ull

/* TextSprite::setString GOTs */
#define APPFW_GOT_SET_STRING_RID 0x47D0D48ull
#define APPFW_GOT_SET_STRING_CSTR 0x47D0010ull

/* Native 0x289 (scr7001_1005) option picker (pilot_ui_option_2a7.inc) */
#define PILOT_OPT_SCREEN_ID        0x289u
/* FX30 stock setting groups are 0..0x4B7 and 0x4B8..0x4BA are invalid sentinels
 * checked by slot 192 (0x1dbcec0). Use 0x536 (same as A6700), safely above 0x4BA. */
#define PILOT_OPT_GROUP_ID         0x536u
#define APPFW_STOCK_OPT_DESC_OFF   0x43769E8ull /* group 0x5 2-row 0x289 descriptor (0xA0 B) */
#define APPFW_STOCK_OPT_ROW_OFF    0x43790F8ull /* group 0x5 row[0] template (0x98 B) */
#define APPFW_OPT_DESC_SIZE        0xA0ull
#define APPFW_OPT_ROW_SIZE         0x98ull
#define APPFW_ACCESSOR_VTABLE_OFF  0x431A878ull /* GOT 0x470CC70 -> +0x10 has 295 slots */
#define APPFW_ACCESSOR_HEADER_QWS  2u
#define APPFW_ACCESSOR_SLOTS       295u
#define APPFW_ACC_SLOT_GET_GROUP_DESC   2u
#define APPFW_ACC_SLOT_GET_ROW_DESC     4u
#define APPFW_ACC_SLOT_IS_ROW_VISIBLE   49u
#define APPFW_ACC_SLOT_GET_SETTING_VAL  72u
#define APPFW_ACC_SLOT_ITEM_TO_GROUP    84u
#define APPFW_ACC_SLOT_GET_ROW_STRUCT   189u
#define APPFW_ACC_SLOT_GET_GROUP_STRUCT 192u
#define APPFW_GOT_2A7_CONFIRM      0x47CA3C8ull /* -> 0x247a28c */
#define APPFW_2A7_GET_FOCUSED_OFF  0x2479E9Cull /* returns const uint32_t * */
#define APPFW_2A7_CLOSE_OFF        0x247A204ull /* closes 0x289 back to caller screen */

/* Native 0x243 (scr7187_0004) busy dialog (pilot_ui_busy_260.inc) */
#define PILOT_BUSY_SCREEN_ID         0x243u
#define PILOT_BUSY_MSG_RID           0x02006070u
#define APPFW_CTRL_FACTORY_260_OFF   0x1FE5908ull
#define APPFW_260_HANDLE_OFF         0x10F48ull
#define APPFW_260_MGR_OFF            0x10F50ull

/* LiveView text widget (pilot_lv_text_widget.inc)
 * Layout record stride is 0x58 bytes (vs 0x60 on A6700); view_string param starts
 * at widget + 0x1B8 (vs 0x1D0 on A6700) and arg_count is at param + 0xAD0. */
#define APPFW_LV_LCD_VTABLE_UPDATE_OFF  0x440D430ull
#define APPFW_LV_LCD_UPDATE_ORIG_OFF    0x20AE024ull
#define APPFW_LV_EVF_VTABLE_UPDATE_OFF  0x4413E38ull
#define APPFW_LV_EVF_UPDATE_ORIG_OFF    0x21227E0ull
#define APPFW_LV_LCD_LAYOUT_GOT_OFF     0x47A7E58ull
#define APPFW_LV_LCD_LAYOUT_OFF         0x44B3468ull
#define APPFW_LV_EVF_LAYOUT_GOT_OFF     0x4742B60ull
#define APPFW_LV_EVF_LAYOUT_OFF         0x44256A0ull
#define APPFW_LV_LCD_TEXT_IDX           202u /* No984_IntervalshootingcancelguideMessage */
#define APPFW_LV_EVF_TEXT_IDX           180u /* No583_IntervalshootingcancelguideMessage */
#define APPFW_LV_LAYOUT_RECORD_STRIDE   0x58u
#define APPFW_VIEW_MODEL_GET_OFF        0x1725F18ull
#define APPFW_VIEW_STRING_PARAM_GET_OFF 0x1776AB4ull
#define APPFW_VIEW_STRING_UPDATE_OFF    0x1777B60ull
#define APPFW_VIEW_STRING_TYPE_OFF      0x78896B0ull
#define APPFW_VIEW_WIDGET_COUNT_OFF     0x5DD0ull
#define APPFW_VIEW_WIDGETS_OFF          0xA05DF8ull
#define APPFW_VIEW_STRING_PARAM_OFF     0x1B8ull
#define LV_TEXT_VISIBLE_OFF             0x2Cu
#define LV_TEXT_RID_OFF                 0x30u
#define LV_TEXT_CSTR_OFF                0x38u
#define LV_TEXT_ARG_COUNT_OFF           0xAD0u
#define LV_TEXT_GEOMETRY_OFF            0x18u
#define LV_TEXT_FONTS_OFF               0x44u

#endif /* PILOT_MENU_UI_TARGET_FX30_H */
