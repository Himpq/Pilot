#pragma once
#define APPFW_ACC_SLOT_FN_LIST          213u /* +0x6A8 */
#define APPFW_FN_LIST_OFF               0x22E1AD4ull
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

#define APPFW_VIEW_WIDGET_COUNT_OFF     0x5DD0ull
#define APPFW_VIEW_WIDGETS_OFF          0xA05E00ull
