/* SPDX-License-Identifier: MIT
 * ILCE-6700 2.00 scr0019_0007 (0x229), the cable-insertion dialog. */
#ifndef PILOT_SDB_USB_MENU_H
#define PILOT_SDB_USB_MENU_H

#include <link.h>
#include <time.h>

enum {
    USB_LAYOUT = 0x4fd2f90, USB_CONTROL = 0x4a6ec98,
    USB_LAYOUT_SLOT = 0x4ee8ea0, USB_CONTROL_SLOT = 0x4ef3140,
    USB_ENTER_SLOT = 0x4ee4280, USB_ENTER = 0x28b906c,
    USB_CLOSE_SLOT = 0x4e6ecb8, USB_UNPLUG_SLOT = 0x4ef7ef0, USB_UNPLUG = 0x28b8dd8,
    USB_HELP_SLOT = 0x4eb7140, USB_HELP = 0x28b94f4,
    USB_UPDATE_SLOT = 0x4c75380, USB_UPDATE = 0x26609fc,
    USB_MODEL_BEGIN = 0x2183410, USB_MODEL_END = 0x2183434, USB_NOTIFY = 0x2d0d52c,
    USB_CLOSE = 0x28b8edc, USB_FOCUS = 0x2183778, USB_FOCUS_MEMBER = 0x11b38,
    USB_RID = 0x02fffd01, USB_BUTTON = 1, USB_LABEL = 2,
    USB_WIDGETS = 13
};

struct usb_rect { int32_t x, y, w, h; };
struct usb_view_item {
    uintptr_t type;
    uint32_t index, reserved;
    const char *name;
    uint64_t data;
    struct usb_rect rect;
    uint32_t flags, rid, style[6], group, key;
    uint64_t tail;
};
struct usb_focus_item {
    uintptr_t type;
    uint32_t index;
    struct usb_rect rect;
    uint32_t group, key, reserved;
};
_Static_assert(sizeof(struct usb_view_item) == 96, "USB view ABI");
_Static_assert(sizeof(struct usb_focus_item) == 40, "USB focus ABI");

struct usb_dialog {
    struct usb_view_item view[USB_WIDGETS + 1];
    struct usb_focus_item focus[USB_WIDGETS + 1];
};

static struct usb_dialog usb_dialog;
static uintptr_t usb_app;
static int usb_requested;
/* The presenter indexes buttons 7..4 and labels 12..9 directly. Leave those
 * indices intact. Reuse only the two horizontal separator sprites, keeping
 * both the header text and the footer guide. No model enum is added. */
static int usb_layout_build(struct usb_dialog *ui, uintptr_t base)
{
    static const uint32_t labels[] = {0x020084b6, 0x020086ff, 0x02008eee, 0x020081ab};
    static const uint32_t keys[] = {0xacb, 0xacd, 0xace, 0xacf};
    if (ui->view[3].rid != 0x020080f4 || ui->view[1].rid != 0x02000318 ||
        ui->view[2].rid != 0x02000333 || ui->view[8].type != base + 0x8343d30)
        return 0;
    for (unsigned i = 0; i <= USB_WIDGETS; ++i) {
        if (ui->view[i].index != i || ui->focus[i].index != i ||
            ui->view[i].type != ui->focus[i].type ||
            memcmp(&ui->view[i].rect, &ui->focus[i].rect, sizeof(struct usb_rect)))
            return 0;
    }
    for (unsigned i = 0; i < 4; ++i) {
        if (ui->view[7-i].key != keys[i] || ui->focus[7-i].key != keys[i] ||
            ui->view[7-i].type != base + 0x8343db0 ||
            ui->view[12-i].type != base + 0x8343b90 ||
            ui->view[12-i].rid != labels[i])
            return 0;
    }
    ui->view[USB_BUTTON] = ui->view[4];
    ui->focus[USB_BUTTON] = ui->focus[4];
    ui->view[USB_LABEL] = ui->view[9];
    ui->focus[USB_LABEL] = ui->focus[9];
    ui->view[USB_BUTTON].name = "PilotUsbButton";
    ui->view[USB_LABEL].name = "PilotUsbLabel";
    ui->view[USB_LABEL].rid = USB_RID;
    for (unsigned i = USB_BUTTON; i <= USB_LABEL; ++i) {
        ui->view[i].index = ui->focus[i].index = i;
        /* Stock no-setting sentinels, also used by the title. */
        ui->view[i].group = ui->focus[i].group = 0x820;
        ui->view[i].key = ui->focus[i].key = 0x23c2;
    }
    for (unsigned i = 0; i < 5; ++i) {
        unsigned button = i == 4 ? USB_BUTTON : 7 - i;
        unsigned label = i == 4 ? USB_LABEL : 12 - i;
        int y = 80 + (int)i * 66;
        ui->view[button].rect.y = ui->focus[button].rect.y = y;
        ui->view[label].rect.y = ui->focus[label].rect.y = y + 5;
    }
    return 1;
}

typedef int (*usb_event_fn)(void *, const void *);
typedef unsigned (*usb_focus_fn)(void *);

enum usb_stage {
    USB_IDLE, USB_STARTING, USB_WAIT_HOST, USB_LINK_UP, USB_BUSY, USB_NO_CABLE,
    USB_ERROR, USB_INACTIVE
};
static int usb_stage;
static unsigned usb_focus_model;

/* scr0019_0007 is event-driven. Invalidate its focus model in a stock
 * transaction without moving the cursor or changing a USB setting. */
static void usb_redraw(void)
{
    unsigned field = __atomic_load_n(&usb_focus_model, __ATOMIC_ACQUIRE);
    if (!usb_app || field < 0x1136 || field > 0x1139) return;
    typedef void (*transaction_fn)(void *);
    typedef void (*notify_fn)(unsigned);
    uintptr_t guard[2] = {0};
    ((transaction_fn)(usb_app + USB_MODEL_BEGIN))(guard);
    ((notify_fn)(usb_app + USB_NOTIFY))(field);
    ((transaction_fn)(usb_app + USB_MODEL_END))(guard);
}

static void usb_status(int stage)
{
    __atomic_store_n(&usb_stage, stage, __ATOMIC_RELEASE);
    usb_redraw();
}

static int usb_current(void)
{
    return __atomic_load_n(&usb_stage, __ATOMIC_ACQUIRE);
}

struct usb_strings {
    const char *title;
    const char *host;
    const char *back;
    const char *status[USB_INACTIVE + 1];
};

#define USB_HOST_CIDR "192.168.77.1/30"
static const struct usb_strings usb_strings[] = {
    [PILOT_UI_LANG_EN] = {
        .title = "USB Ethernet (SDB)",
        .host = "Computer IP   " USB_HOST_CIDR,
        .back = "Back and close",
        .status = {
            [USB_STARTING] = "Starting USB Ethernet",
            [USB_WAIT_HOST] = "Waiting for computer",
            [USB_LINK_UP] = "USB Ethernet connected",
            [USB_BUSY] = "USB controller busy",
            [USB_NO_CABLE] = "USB disconnected",
            [USB_ERROR] = "USB Ethernet failed to start",
            [USB_INACTIVE] = "SDB unavailable",
        },
    },
    [PILOT_UI_LANG_ZH] = {
        .title = "USB 网卡 (SDB)",
        .host = "电脑 IP   " USB_HOST_CIDR,
        .back = "返回并关闭",
        .status = {
            [USB_STARTING] = "正在启动 USB 网卡",
            [USB_WAIT_HOST] = "等待电脑连接",
            [USB_LINK_UP] = "USB 网卡已连接",
            [USB_BUSY] = "USB 控制器被占用",
            [USB_NO_CABLE] = "USB 已断开",
            [USB_ERROR] = "USB 网卡启动失败",
            [USB_INACTIVE] = "SDB 暂不可用",
        },
    },
    [PILOT_UI_LANG_DE] = {
        .title = "USB-Netzwerk (SDB)",
        .host = "PC-IP   " USB_HOST_CIDR,
        .back = "Zurück und schließen",
        .status = {
            [USB_STARTING] = "USB-Netzwerk wird gestartet",
            [USB_WAIT_HOST] = "Warte auf Computer",
            [USB_LINK_UP] = "USB-Netzwerk verbunden",
            [USB_BUSY] = "USB-Controller belegt",
            [USB_NO_CABLE] = "USB getrennt",
            [USB_ERROR] = "USB-Start fehlgeschlagen",
            [USB_INACTIVE] = "SDB nicht verfügbar",
        },
    },
};
#undef USB_HOST_CIDR

/* The cable dialog uses a native resource ID. Keep it in sync with the
 * status page without resolving the UI provider on every render. */
static const struct usb_strings *usb_text = &usb_strings[PILOT_UI_LANG_EN];

static int usb_set_language(int lang)
{
    if ((size_t)lang >= sizeof(usb_strings) / sizeof(usb_strings[0]))
        lang = PILOT_UI_LANG_EN;
    const struct usb_strings *text = &usb_strings[lang];
    if (pilot_ui_set_rid_override(USB_RID, text->title) != PILOT_STATUS_OK) return 0;
    __atomic_store_n(&usb_text, text, __ATOMIC_RELEASE);
    return 1;
}

static void usb_language_changed(const char *code, int lang, void *user)
{
    (void)code;
    (void)user;
    if (usb_app && usb_set_language(lang) && usb_current() != USB_IDLE)
        usb_redraw();
}

typedef void (*usb_update_fn)(void *, uint32_t);

/* The same scr0019_0007 presenter owns both states. Keep the camera's
 * control stack, unplug handler and display routing (LCD/EVF) intact.
 * Only the native rendering thread touches view parameters. */
static void usb_update(void *presenter, uint32_t flag)
{
    int stage = usb_current();
    uint8_t *view = *(uint8_t **)((uint8_t *)presenter + 8);
    uint8_t *model = *(uint8_t **)((uint8_t *)presenter + 16);
    if (!stage || !view || model != view + 16 ||
        *(uint64_t *)(view + 0x5dd0) < USB_WIDGETS) goto stock;
    uint8_t *param[USB_WIDGETS];
    for (int i = 1; i < USB_WIDGETS; ++i) {
        uint8_t *entry = model + i * 24;
        param[i] = *(uint8_t **)(entry + 16);
        if (!param[i] || *(uintptr_t *)entry != *(uintptr_t *)usb_dialog.view[i].type)
            goto stock;
    }
    const struct usb_strings *text = __atomic_load_n(&usb_text, __ATOMIC_ACQUIRE);
    const int up = stage == USB_WAIT_HOST || stage == USB_LINK_UP;
    const char *const lines[USB_WIDGETS] = {
        [3] = text->title,
        [12] = text->status[stage],
        [11] = up ? USB_SDB_ENDPOINT : "",
        [10] = up ? text->host : "",
        [9] = "",
        [USB_LABEL] = text->back
    };
    for (int i = 1; i < USB_WIDGETS; ++i) {
        uint8_t *p = param[i];
        if (lines[i]) {
            p[0x2c] = lines[i][0] != 0;
            *(uint32_t *)(p + 0x30) = UINT32_MAX;
            *(const char **)(p + 0x38) = lines[i];
            *(uint32_t *)(p + 0x328) = 0;
            p[0x341] = 0;
        } else if (i != 8) {
            p[0x2c] = i == USB_BUTTON;
        }
    }
    uintptr_t *ops = *(uintptr_t **)view;
    ((usb_update_fn)ops[4])(view, 1);
    return;
stock:
    ((usb_update_fn)(usb_app + USB_UPDATE))(presenter, flag);
}

static void usb_stop_dialog(void)
{
    if (__atomic_exchange_n(&usb_stage, USB_IDLE, __ATOMIC_ACQ_REL))
        __atomic_store_n(&usb_requested, -1, __ATOMIC_RELEASE);
}

static int usb_back(void *ctrl, const void *event)
{
    usb_stop_dialog();
    return ((usb_event_fn)(usb_app + USB_CLOSE))(ctrl, event);
}

static int usb_unplug(void *ctrl, const void *event)
{
    usb_stop_dialog();
    return ((usb_event_fn)(usb_app + USB_UNPLUG))(ctrl, event);
}

static int usb_help(void *ctrl, const void *event)
{
    usb_focus_fn get = (usb_focus_fn)(usb_app + USB_FOCUS);
    if (usb_current() || get((uint8_t *)ctrl + USB_FOCUS_MEMBER) == USB_BUTTON)
        return 1;
    return ((usb_event_fn)(usb_app + USB_HELP))(ctrl, event);
}

static int usb_enter(void *ctrl, const void *event)
{
    if (usb_current()) return usb_back(ctrl, event);
    usb_focus_fn get = (usb_focus_fn)(usb_app + USB_FOCUS);
    if (get((uint8_t *)ctrl + USB_FOCUS_MEMBER) != USB_BUTTON)
        return ((usb_event_fn)(usb_app + USB_ENTER))(ctrl, event);
    /* The native controller assigns one of four focus fields according
     * to its display layer. Use the same key as its directional handler. */
    unsigned field = *(uint32_t *)((uint8_t *)ctrl + USB_FOCUS_MEMBER + 0x150);
    __atomic_store_n(&usb_focus_model, field, __ATOMIC_RELEASE);
    if (usb_listener_ready()) {
        usb_status(USB_STARTING);
        __atomic_store_n(&usb_requested, 1, __ATOMIC_RELEASE);
    } else {
        usb_status(USB_INACTIVE);
    }
    return 1;
}

static int usb_find_app(struct dl_phdr_info *info, size_t size, void *out)
{
    (void)size;
    if (!info->dlpi_name) return 0;
    const char *name = strrchr(info->dlpi_name, '/');
    if (strcmp(name ? name + 1 : info->dlpi_name, "appFw.so")) return 0;
    *(uintptr_t *)out = info->dlpi_addr;
    return 1;
}

static int usb_menu_install(const PilotApi *api, uintptr_t base)
{
    if (!base || !api->memory_patch || !api->memory_read) return 0;
    if (usb_app) return usb_app == base;
    struct slot { uintptr_t off, before, after; } slots[] = {
        {USB_UPDATE_SLOT, base + USB_UPDATE, (uintptr_t)usb_update},
        {USB_CLOSE_SLOT, base + USB_CLOSE, (uintptr_t)usb_back},
        {USB_UNPLUG_SLOT, base + USB_UNPLUG, (uintptr_t)usb_unplug},
        {USB_HELP_SLOT, base + USB_HELP, (uintptr_t)usb_help},
        {USB_ENTER_SLOT, base + USB_ENTER, (uintptr_t)usb_enter},
        {USB_CONTROL_SLOT, base + USB_CONTROL, (uintptr_t)usb_dialog.focus},
        {USB_LAYOUT_SLOT, base + USB_LAYOUT, (uintptr_t)usb_dialog.view}
    };
    static const uint32_t code[][2] = {
        {USB_UNPLUG, 0xa9b97bfd}, {USB_HELP, 0xa9b87bfd}, {USB_UPDATE, 0xa9bc7bfd},
        {USB_MODEL_BEGIN, 0xa9be7bfd}, {USB_MODEL_END, 0xa9be7bfd}, {USB_NOTIFY, 0xa9bc7bfd},
        {USB_ENTER, 0xa9b87bfd}, {USB_FOCUS, 0xa9bf7bfd}, {USB_CLOSE, 0xa9be7bfd},
        {0x266078c, 0xd28001a2}, {0x24ee068, 0xd28001a2}
    };
    for (size_t i = 0; i < sizeof(code)/sizeof(code[0]); ++i) {
        uint32_t word;
        if (api->memory_read(base + code[i][0], &word, sizeof(word)) != PILOT_STATUS_OK ||
            word != code[i][1]) return 0;
    }
    if (api->memory_read(base + USB_LAYOUT, usb_dialog.view, sizeof(usb_dialog.view)) ||
        api->memory_read(base + USB_CONTROL, usb_dialog.focus, sizeof(usb_dialog.focus)) ||
        !usb_layout_build(&usb_dialog, base)) return 0;
    if (!usb_set_language(pilot_ui_get_language())) return 0;
    usb_app = base;
    for (size_t i = 0; i < sizeof(slots)/sizeof(slots[0]); ++i) {
        if (api->memory_patch(base + slots[i].off, &slots[i].before, &slots[i].after,
                              sizeof(uintptr_t)) == PILOT_STATUS_OK) continue;
        while (i) {
            --i;
            if (api->memory_patch(base + slots[i].off, &slots[i].after, &slots[i].before,
                                  sizeof(uintptr_t)) != PILOT_STATUS_OK)
                return 0;
        }
        usb_app = 0;
        (void)pilot_ui_set_rid_override(USB_RID, NULL);
        return 0;
    }
    return 1;
}

/* A late worker completion must not reopen a dismissed status page. */
static void usb_publish(int value)
{
    int old = usb_current();
    while (old && old != value) {
        if (__atomic_compare_exchange_n(&usb_stage, &old, value, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
            usb_redraw();
            break;
        }
    }
}

#endif
