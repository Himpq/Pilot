/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: MIT
 * Pilot: https://github.com/Himpq/Pilot
 * Research: https://github.com/Himpq/FireHydrant (see Pilot NOTICE.md)
 */
/* Sony ILCE-6700 (Ver. 2.00) appFw.so offsets for pilot_menu_ui.
 * Included by pilot_menu_ui.c before all .inc components. */
#ifndef PILOT_MENU_UI_TARGET_A6700_H
#define PILOT_MENU_UI_TARGET_A6700_H

/* Screen & menu group IDs */
#define PILOT_GROUP_ID 0x535u
#define PILOT_MAIN_MENU_SCREEN_ID 0x292u
#define PILOT_LIST_SCREEN_ID 0x293u
#define PILOT_DETAIL_SCREEN_ID 0x1C3u
#define DETAIL_DIM_FLAG_OFF 0x8FCu
#define SCREEN_NONE 0x42Bu

/* Main menu table & non-setting descriptor tree */
#define APPFW_GOT_MENU_TABLE 0x4EA8A68ull
#define APPFW_MENU_TABLE_OFF 0x44B8AB0ull
#define APPFW_MENU_TABLE_SIZE 0xF908ull
#define APPFW_CUSTOM_GROUP_OFF 0xDE68ull /* 0x44C6918 - 0x44B8AB0 */
#define APPFW_CUSTOM_SLOT12_OFF 0xDF98ull /* 0x44C6A48 - 0x44B8AB0 */
#define APPFW_CUSTOM_STOCK_COUNT 12u

/* Non-setting row template: 0x4BF0090 (verified in camera menu). */
#define APPFW_STOCK_DESC_293_OFF 0x4BF0090ull
#define APPFW_STOCK_ITEM_DESC_OFF 0x4BF8828ull
#define APPFW_DESC_SIZE 0x60ull
#define APPFW_DESC_COUNT_OFF 0x50ull
#define APPFW_ITEM_ENTRY_SIZE 0x10ull
#define APPFW_ITEM_DESC_SIZE 0xB0ull
#define APPFW_ITEM_DESC_VIS_OFF 0x58ull
#define APPFW_VISIBILITY_OK_OFF 0x2351858ull
#define APPFW_GOT_NONSETTING_TREE 0x4EA32E0ull
#define APPFW_NONSETTING_TREE_OFF 0x8394BE0ull
#define APPFW_TREE_INSERT_OFF 0x236C014ull

/* Page table & screen layouts */
#define APPFW_GOT_PAGE_TABLE 0x4E48818ull
#define APPFW_PAGE_TABLE_OFF 0x44CA518ull
#define APPFW_PAGE_ENTRY_SIZE 0x58ull
#define APPFW_PAGE_STOCK_COUNT 0x42Cu

#define APPFW_GOT_LAYOUT_1C3 0x4E4C8C8ull
#define APPFW_LAYOUT_1C3_OFF 0x4FD7130ull
#define APPFW_LAYOUT_1C3_ITEMS 13u

#define APPFW_GOT_CTRL_ITEMS_1C3 0x4E9A470ull
#define APPFW_CTRL_ITEMS_1C3_OFF 0x4AE9210ull
#define APPFW_CTRL_ITEM_SIZE 0x28ull

#define APPFW_GOT_LAYOUT_293 0x4E77818ull
#define APPFW_LAYOUT_293_OFF 0x508C270ull
#define APPFW_LAYOUT_293_ITEMS 12u

#define APPFW_LAYOUT_ITEM_SIZE 0x60ull

/* Detail screen (0x1C3) text & toggle layout slot indices */
#define DETAIL_TEXT_LAYOUT_INDICES { \
    6u,  /* No2_bodyinformation */ \
    10u, /* No3_versionbody */ \
    5u,  /* No4_lensinformation */ \
    9u,  /* No5_versionlens */ \
}
#define DETAIL_UPDATE_BG_IDX 7u
#define DETAIL_OK_IDX 8u
#define DETAIL_UPDATE_LBL_IDX 12u

/* View & controller factories */
#define APPFW_VIEW_FACTORY_1C3_OFF 0x26620E0ull
#define APPFW_CTRL_FACTORY_1C3_OFF 0x24B2624ull
#define APPFW_VIEW_FACTORY_293_OFF 0x25CB2ECull
#define APPFW_CTRL_FACTORY_293_OFF 0x252DD08ull

/* scr7001_1004 (0x293) button-handler GOTs & navigation primitives */
#define APPFW_GOT_BTN_CONFIRM 0x4ED84A0ull /* -> 0x29eb830 (fires on select) */
#define APPFW_GOT_BTN_RIGHT   0x4E49748ull /* -> 0x29eb148 */
#define APPFW_GOT_BTN_LEFT    0x4E548D0ull /* -> 0x29eb0c8 */
#define APPFW_GOT_BTN_BACK    0x4E666F8ull /* -> 0x29ebb1c */
#define APPFW_GOT_BTN_BACK2   0x4EDE688ull /* -> 0x29ec030 (wrapper calling 0x29ebb1c directly) */
#define APPFW_GOT_1C3_CONFIRM 0x4EB0FE0ull /* -> 0x28fc214 (0x1C3 button confirm) */
#define APPFW_293_GET_FOCUSED_ITEM_OFF 0x29EAAC4ull
#define APPFW_GET_CUR_GROUP_OFF 0x2F731D8ull
#define APPFW_GET_SEL_ROW_OFF 0x2F73228ull
#define APPFW_GET_CUR_ITEM_OFF 0x2F73278ull
#define APPFW_MENU_ITEM_IS_NAVIGABLE_OFF 0x22DC8BCull
#define APPFW_MENU_ITEM_OPEN_OFF 0x22DC94Cull
#define APPFW_MENU_ITEM_RESOLVE_SCREEN_OFF 0x22DC288ull
#define APPFW_293_GENERIC_OPEN_OFF 0x29EAB8Cull
#define PILOT_GENERIC_OPEN_SKIP 0x42Bu
#define APPFW_293_CURSOR_OBJ_OFF 0x11B38ull
#define APPFW_CURSOR_NEXT_OFF 0x2185B98ull
#define APPFW_CURSOR_PREV_OFF 0x2185B00ull
#define APPFW_CURSOR_IDX_OFF 328ull
#define APPFW_CURSOR_COUNT_OFF 336ull
#define APPFW_GOT_ISNAV_TABLE 0x4E5B430ull

/* Controller lifecycle hooks (pilot_ui_navigation.inc) */
#define APPFW_293_ON_ENTER_OFF 0x29EB2ECull
#define APPFW_CURSOR_FOCUS_ITEM_OFF 0x2185CE0ull
#define APPFW_CURSOR_GET_INDEX_OFF 0x2183778ull

/* TextSprite::setString GOTs */
#define APPFW_GOT_SET_STRING_RID 0x4F1FE98ull
#define APPFW_GOT_SET_STRING_CSTR 0x4F1F010ull

/* Native 0x2A7 (scr7001_1005) option picker (pilot_ui_option_2a7.inc) */
#define PILOT_OPT_SCREEN_ID        0x2A7u
#define PILOT_OPT_GROUP_ID         0x536u
#define APPFW_STOCK_OPT_DESC_OFF   0x4BE5F58ull /* group 0x33B On/Off descriptor (0xB0 B) */
#define APPFW_STOCK_OPT_ROW_OFF    0x4BB14F8ull /* group 0x33B row[0] template (0xA0 B) */
#define APPFW_OPT_DESC_SIZE        0xB0ull
#define APPFW_OPT_ROW_SIZE         0xA0ull
#define APPFW_ACCESSOR_VTABLE_OFF  0x4B4DBD0ull /* GOT 0x4E5B430 -> +0x10 has 313 slots */
#define APPFW_ACCESSOR_HEADER_QWS  2u
#define APPFW_ACCESSOR_SLOTS       313u
#define APPFW_ACC_SLOT_FN_LIST          213u /* +0x6A8 */
#define APPFW_FN_LIST_OFF               0x22E1AD4ull
#define APPFW_ACC_SLOT_GET_GROUP_DESC   2u
#define APPFW_ACC_SLOT_GET_ROW_DESC     4u
#define APPFW_ACC_SLOT_SET_BY_KEY       7u
#define APPFW_ACC_SLOT_APPLY_BY_KEY     11u
#define APPFW_ACC_SLOT_IS_ROW_VISIBLE   50u
#define APPFW_ACC_SLOT_IS_ROW_ENABLED   51u
#define APPFW_ACC_SLOT_GET_SETTING_VAL  82u
#define APPFW_ACC_SLOT_ITEM_TO_GROUP    94u
#define APPFW_ACC_SLOT_GET_ROW_STRUCT   203u
#define APPFW_ACC_SLOT_GET_GROUP_STRUCT 206u
#define APPFW_GOT_2A7_CONFIRM      0x4F19520ull /* -> 0x29ed258 */
#define APPFW_2A7_GET_FOCUSED_OFF  0x29ECE68ull /* returns const uint32_t * */
#define APPFW_2A7_CLOSE_OFF        0x29ED1D0ull /* closes 0x2A7 back to caller screen */

/* Native 0x260 (scr7187_0004) busy dialog (pilot_ui_busy_260.inc) */
#define PILOT_BUSY_SCREEN_ID         0x260u
#define PILOT_BUSY_MSG_RID           0x0200606Cu
#define APPFW_CTRL_FACTORY_260_OFF   0x250E390ull
#define APPFW_260_HANDLE_OFF         0x11B20ull /* 0x11000 + 0xB20 */
#define APPFW_260_MGR_OFF            0x11B28ull /* 0x11000 + 0xB28 */

/* LiveView text widget (pilot_lv_text_widget.inc) */
#define APPFW_LV_LCD_VTABLE_UPDATE_OFF  0x4C6DBF8ull
#define APPFW_LV_LCD_UPDATE_ORIG_OFF    0x25D8960ull
#define APPFW_LV_EVF_VTABLE_UPDATE_OFF  0x4C74600ull
#define APPFW_LV_EVF_UPDATE_ORIG_OFF    0x2650B08ull
#define APPFW_LV_LCD_LAYOUT_GOT_OFF     0x4EF70A8ull
#define APPFW_LV_LCD_LAYOUT_OFF         0x50749F0ull
#define APPFW_LV_EVF_LAYOUT_GOT_OFF     0x4E91820ull
#define APPFW_LV_EVF_LAYOUT_OFF         0x4FD96B0ull
#define APPFW_LV_LCD_TEXT_IDX           391u /* No1339_FooterTouchBackgroundDefocusSettingBeltValueName */
#define APPFW_LV_EVF_TEXT_IDX           263u /* No583_IntervalshootingcancelguideMessage */
#define APPFW_LV_LAYOUT_RECORD_STRIDE   0x60u
#define APPFW_VIEW_MODEL_GET_OFF        0x19452F8ull
#define APPFW_VIEW_STRING_PARAM_GET_OFF 0x19A61B0ull
#define APPFW_VIEW_STRING_UPDATE_OFF    0x19A78E8ull
#define APPFW_VIEW_STRING_TYPE_OFF      0x8343B90ull
#define APPFW_VIEW_WIDGET_COUNT_OFF     0x5DD0ull
#define APPFW_VIEW_WIDGETS_OFF          0xA05E00ull
#define APPFW_VIEW_STRING_PARAM_OFF     0x1D0ull
#define LV_TEXT_VISIBLE_OFF             0x2Cu
#define LV_TEXT_RID_OFF                 0x30u
#define LV_TEXT_CSTR_OFF                0x38u
#define LV_TEXT_ARG_COUNT_OFF           0x328u
#define LV_TEXT_GEOMETRY_OFF            0x18u
#define LV_TEXT_FONTS_OFF               0x44u

/* Fn candidate IDs in the filtered list returned by APPFW_FN_LIST_OFF. */
#define PILOT_FN_STILL           0x1bu
#define PILOT_FN_MOVIE           0x1cu
#define PILOT_FN_COLOR_TAB       3u
#define PILOT_FN_COLOR           0x13u
#define PILOT_FN_LOOK            0x197u /* Creative Look, used for native state lookup */
#define PILOT_FN_SETUP           7u
#define PILOT_FN_OPERATION       0x31u
#define PILOT_FN_OPERATION_TITLE 0x020061bbu
#define PILOT_FN_PAGE_ROWS       7u
#define PILOT_FN_STILL_STOCK_ROWS 1u
#define PILOT_FN_MOVIE_STOCK_ROWS 2u

/* scr0135_0004 slot selection and scr7001_1006 page assembly. */
#define APPFW_FN_PANEL_UPDATE_SLOT 0x4c6e300ull
#define APPFW_FN_SETUP_UPDATE_SLOT 0x4c74be8ull
#define APPFW_FN_PANEL_UPDATE      0x25df178ull
#define APPFW_FN_SETUP_UPDATE      0x26585f0ull
#define APPFW_FN_STILL_GRID        0x3825da0ull
#define APPFW_FN_MOVIE_GRID        0x3825d10ull
#define APPFW_FN_TEXT_HOST         0x02000625u
#define APPFW_FN_PANEL_GRID        0x3822038ull
#define APPFW_FN_SLOT_CONFIRM_GOT 0x4eaf4e0ull
#define APPFW_FN_SLOT_CONFIRM     0x2957a04ull
#define APPFW_FN_PICK_GOT         0x4ecfdb0ull
#define APPFW_FN_PICK             0x29f0ab4ull
#define APPFW_FN_PICK_CLOSE       0x29efef4ull
#define APPFW_FN_CURSOR_FOR_ITEM  0x2183720ull
#define APPFW_FN_LIST_CONTROLLER  0x8c47e38ull
#define APPFW_FN_LIST_VIEW        0x8c4d478ull
#define APPFW_FN_PAGE_LAST        0x22cf8a0ull
#define APPFW_FN_PAGE_SLOT        231u
#define APPFW_FN_COLUMN           0x2f8bde8ull
#define APPFW_FN_TAB              0x2f72940ull
#define APPFW_FN_GROUP            0x2f729b8ull
#define APPFW_FN_ROW              0x2f72990ull
#define APPFW_FN_TARGET           0x2f73250ull
#define APPFW_FN_FOCUS            0x2f73278ull
#define APPFW_FN_PANEL_INIT_SLOT  0x4cce230ull
#define APPFW_FN_PANEL_INIT       0x294f828ull
#define APPFW_FN_CURSOR_SET_SKIP  0x2183dd0ull
#define APPFW_FN_CURSOR_ITEM      0x2185774ull
#define APPFW_FN_CTRL_ROW_CALL    0x294e9ecull
#define APPFW_FN_CTRL_ITEM        0x294e8dcull
#define APPFW_FN_VIEW_ROW_CALL    0x2950600ull
#define APPFW_FN_VIEW_ITEM        0x2950588ull
#define APPFW_FN_CURSOR_SELECT    0x2185c6cull
#define APPFW_FN_STORE_FOCUS      0x294f4e8ull
#define APPFW_FN_EMPTY_ITEM       0x4afu
#define APPFW_FN_PANEL_CONFIRM_GOT 0x4ee7880ull
#define APPFW_FN_PANEL_CONFIRM     0x294e774ull
#define APPFW_FN_PANEL_OPEN        0x294e5c4ull
#define APPFW_FN_CURSOR_ID         0x2183778ull
#define APPFW_FN_VIEW_CURSOR       0x21f9f20ull
#define APPFW_FN_MODE              0x2f81af0ull
#define APPFW_FN_TITLE_DESC_RETURN 0x22d61fcull
#define APPFW_FN_TITLE_RETURN      0x22dc068ull
#define APPFW_FN_PHOTO_TITLE       0x29f4584ull
#define APPFW_FN_STILL_TITLE       0x2958a2cull
#define APPFW_FN_MOVIE_TITLE       0x2958c84ull
#define APPFW_FN_PANEL_TITLE       0x2950a04ull

#endif /* PILOT_MENU_UI_TARGET_A6700_H */
