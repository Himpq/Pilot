/* SPDX-License-Identifier: MIT
 * Real SDB listener and CLI on loopback, fake USB subsystem. */
#define SDB_HOST_TEST
#define SDB_HAS_USB
#include "../pilot_sdb.c"
#include <assert.h>

static char config[1024];
static int busy, loaded, removed, fail_load, configured, stock_loaded;
static int cable, fail_unload;
static int no_carrier, no_host;
static const struct usb_image *expected_images = usb_ecm;
static FILE *power_handle, *core_handle;
static int storage, power_stops, stop_error;

static int wlan_up;
static unsigned vbus_events;

void sdb_host_test_on_reboot(void) { abort(); }

static PilotStatus read_conf(const PilotFileApi *f, const char *name,
                             void *data, size_t cap, size_t *len)
{
    (void)f;
    assert(!strcmp(name, "wifi.conf"));
    *len = strlen(config);
    assert(*len <= cap);
    memcpy(data, config, *len);
    return PILOT_STATUS_OK;
}

static PilotStatus write_conf(const PilotFileApi *f, const char *name,
                              const void *data, size_t len)
{
    (void)f;
    assert(!strcmp(name, "wifi.conf") && len < sizeof(config));
    memcpy(config, data, len);
    config[len] = 0;
    return PILOT_STATUS_OK;
}

int __wrap_uname(struct utsname *info)
{
    strcpy(info->release, "4.9.337-scel+");
    strcpy(info->machine, "aarch64");
    return 0;
}

DIR *__real_opendir(const char *);
DIR *__wrap_opendir(const char *path)
{
    if (!strcmp(path, "/proc/self/fd")) return __real_opendir(path);
    assert(!strcmp(path, "/sys/class/udc"));
    return __real_opendir("udc");
}

int __wrap_access(const char *path, int mode)
{
    assert(mode == F_OK);
    if (!strcmp(path, "/sys/module/libcomposite") && stock_loaded) return 0;
    errno = ENOENT;
    return -1;
}

int __real_open(const char *, int, ...);
FILE *__real_fopen(const char *, const char *);
FILE *__wrap_fopen(const char *path, const char *mode)
{
    if (!strcmp(path, "/proc/modules"))
        return __real_fopen(storage ? "storage_modules" : "power_modules", mode);
    if (strcmp(path, "/proc/interrupts")) return __real_fopen(path, mode);
    static char row[256];
    int n = snprintf(row, sizeof(row),
                     "99: 3 0 0 0 GIC-0 99 Edge vbus1\n"
                     "100: 1 2 0 %u GIC-0 100 Edge vbus0\n", vbus_events);
    return fmemopen(row, n, "r");
}

int __wrap_open(const char *path, int flags, ...)
{
    if (!strcmp(path, "/sys/class/udc/mock/uevent")) path = busy == 2 ? "buspower" : busy ? "occupied" : "free";
    else if (!strcmp(path, "/sys/class/extcon/extcon0/state"))
        path = cable ? "connected" : "disconnected";
    else if (!strcmp(path, "/sys/class/net/usb0/address")) path = "address";
    else if (!strcmp(path, "/sys/class/net/usb0/carrier"))
        path = no_carrier ? "no_carrier" : "carrier";
    else if (!strcmp(path, "/sys/class/udc/mock/state"))
        path = no_host ? "unattached" : "configured";
    else if (!strcmp(path, "/usr/kmod/libcomposite.ko")) path = "/dev/null";
    else assert(!strcmp(path, "/dev/urandom"));
    return __real_open(path, flags);
}

long __wrap_syscall(long nr, ...)
{
    va_list ap;
    va_start(ap, nr);
    if (nr == SYS_finit_module) {
        assert(!stock_loaded && loaded == removed);
        loaded++;
    } else if (nr == SYS_init_module) {
        int i = loaded - removed - !stock_loaded;
        assert(i >= 0 && i < 3);
        assert(va_arg(ap, const unsigned char *) == expected_images[i].data);
        assert(va_arg(ap, size_t) == expected_images[i].size);
        assert(!strcmp(va_arg(ap, const char *), i == 2 ? USB_SDB_PARAMS : ""));
        if (fail_load && i == 2) {
            va_end(ap);
            errno = EBUSY;
            return -1;
        }
        loaded++;
    } else {
        assert(nr == SYS_delete_module && removed < loaded);
        int i = loaded - removed - 1 - !stock_loaded;
        assert(!strcmp(va_arg(ap, const char *), i < 0 ? "libcomposite" : expected_images[i].name));
        assert(va_arg(ap, int) == O_NONBLOCK);
        if (fail_unload) {
            va_end(ap);
            errno = EBUSY;
            return -1;
        }
        ++removed;
    }
    va_end(ap);
    return 0;
}

/* Use real file descriptors to exercise the handoff without a USB device. */
ssize_t __wrap_readlinkat(int dir, const char *name, char *dst, size_t cap)
{
    (void)dir;
    struct stat actual, core;
    int fd = atoi(name);
    if (power_handle && fd == fileno(power_handle))
        return snprintf(dst, cap, "/dev/usb/usbg_bspwr");
    if (core_handle && !fstat(fd, &actual) && !fstat(fileno(core_handle), &core) &&
        actual.st_ino == core.st_ino && actual.st_dev == core.st_dev)
        return snprintf(dst, cap, "/dev/usb/gadgetcore");
    return -1;
}

int __wrap_ioctl(int fd, unsigned long cmd, ...)
{
    if (cmd == USB_IOC_GADGETCORE_STOP) {
        assert(core_handle && power_handle && fd != fileno(core_handle));
        ++power_stops;
        if (stop_error) { errno = EBUSY; return -1; }
        busy = 0;
        return 0;
    }
    va_list ap;
    va_start(ap, cmd);
    struct ifreq *req = va_arg(ap, struct ifreq *);
    va_end(ap);
    if (!strcmp(req->ifr_name, DEVICE)) {
        if (cmd == SIOCGIFFLAGS)
            req->ifr_flags = __atomic_load_n(&wlan_up, __ATOMIC_ACQUIRE) ? IFF_UP : 0;
        else {
            assert(cmd == SIOCSIFFLAGS);
            __atomic_store_n(&wlan_up, !!(req->ifr_flags & IFF_UP), __ATOMIC_RELEASE);
        }
        return 0;
    }
    assert(!strcmp(req->ifr_name, "usb0"));
    if (cmd == SIOCSIFADDR || cmd == SIOCSIFNETMASK) {
        struct sockaddr_in a;
        memcpy(&a, &req->ifr_addr, sizeof(a));
        assert(a.sin_addr.s_addr == inet_addr(cmd == SIOCSIFADDR ? "192.168.77.2" : "255.255.255.252"));
    } else if (cmd == SIOCGIFFLAGS) req->ifr_flags = 0;
    else {
        assert(cmd == SIOCSIFFLAGS && (req->ifr_flags & IFF_UP));
        ++configured;
    }
    return 0;
}

int __real_bind(int, const struct sockaddr *, socklen_t);
int __wrap_bind(int fd, const struct sockaddr *addr, socklen_t len)
{
    struct sockaddr_in a;
    assert(len == sizeof(a));
    memcpy(&a, addr, sizeof(a));
    assert(ntohs(a.sin_port) == SDB_DISCOVER_PORT || ntohs(a.sin_port) == SDB_PORT);
    assert(a.sin_addr.s_addr == htonl(INADDR_ANY) && !configured);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    return __real_bind(fd, (struct sockaddr *)&a, len);
}

/* Simulate the 2.00 loader's relocations on the actual stock dialog. */
static FILE *firmware;
static const uintptr_t base = 0x7f00000000;
static uintptr_t slots[] = {USB_ENTER_SLOT, USB_CONTROL_SLOT, USB_LAYOUT_SLOT, USB_UPDATE_SLOT,
                            USB_HELP_SLOT, USB_UNPLUG_SLOT, USB_CLOSE_SLOT};
enum { SLOT_COUNT = sizeof(slots) / sizeof(*slots) };
static uintptr_t current[SLOT_COUNT], fail_slot;
static const char *menu_label;
static int menu_language = PILOT_UI_LANG_ZH;
static PilotUiLangChangeFn change_language;

int pilot_ui_get_language_v1(void)
{
    return menu_language;
}

PilotStatus pilot_ui_register_menu_v2(const char *module, const PilotUiMenuSpec *spec)
{
    assert(!strcmp(module, "pilot_sdb.so"));
    assert(spec->lang_count == 3 && spec->on_lang_change);
    for (size_t i = 0; i < spec->lang_count; ++i)
        assert(spec->langs[i].item_count == spec->option_count);
    change_language = spec->on_lang_change;
    change_language("zh", menu_language, spec->lang_user);
    return PILOT_STATUS_OK;
}

int __wrap_dl_iterate_phdr(int (*visit)(struct dl_phdr_info *, size_t, void *), void *arg)
{
    struct dl_phdr_info app = {.dlpi_name = "/appFw.so", .dlpi_addr = base};
    return visit(&app, sizeof(app), arg);
}

PilotStatus pilot_ui_set_rid_override_v1(uint32_t rid, const char *text)
{
    assert(rid == USB_RID);
    menu_label = text;
    return PILOT_STATUS_OK;
}

static PilotStatus read_fw(uintptr_t address, void *out, size_t n)
{
    uintptr_t offset = address - base;
    assert(!fseek(firmware, offset >= 0x4499aa0 ? offset - 0x10000 : offset, SEEK_SET));
    assert(fread(out, 1, n, firmware) == n);
    if (offset == USB_LAYOUT || offset == USB_CONTROL) {
        size_t stride = offset == USB_LAYOUT ? sizeof(struct usb_view_item)
                                             : sizeof(struct usb_focus_item);
        for (size_t i = 0; i < n; i += stride)
            *(uintptr_t *)((char *)out + i) += base;
    }
    return PILOT_STATUS_OK;
}

static PilotStatus patch_fw(uintptr_t address, const void *before, const void *after, size_t n)
{
    size_t i = 0;
    while (i < SLOT_COUNT && slots[i] != address - base) ++i;
    assert(i < SLOT_COUNT && n == sizeof(uintptr_t) && !memcmp(before, &current[i], n));
    if (slots[i] == fail_slot) return PILOT_STATUS_CONFLICT;
    memcpy(&current[i], after, n);
    return PILOT_STATUS_OK;
}

static void test_usb_layout(void)
{
    PilotApi api = {.memory_read = read_fw, .memory_patch = patch_fw};
    firmware = fopen("/appFw.so", "rb");
    assert(firmware);
    uintptr_t orig[SLOT_COUNT];
    for (size_t i = 0; i < SLOT_COUNT; ++i) {
        read_fw(base + slots[i], &orig[i], sizeof(orig[i]));
        current[i] = orig[i] += base;
    }
    for (size_t i = 0; i < SLOT_COUNT; ++i) {
        fail_slot = slots[i];
        assert(!usb_menu_install(&api, base));
        assert(!usb_app && !menu_label && !memcmp(current, orig, sizeof(orig)));
    }
    fail_slot = 0;
    assert(usb_menu_install(&api, base) && menu_label);
    assert(!strcmp(menu_label, "USB 网卡 (SDB)"));
    assert(current[0] == (uintptr_t)usb_enter && current[1] == (uintptr_t)usb_dialog.focus &&
           current[2] == (uintptr_t)usb_dialog.view);
    assert(usb_dialog.view[USB_LABEL].rid == USB_RID);
    int end = 0;
    for (int i = 0; i < 5; ++i) {
        int id = i == 4 ? USB_BUTTON : 7 - i;
        struct usb_rect *r = &usb_dialog.view[id].rect;
        assert(r->y >= end && !memcmp(r, &usb_dialog.focus[id].rect, sizeof(*r)));
        end = r->y + r->h;
    }
    assert(end <= 420);
    /* Simulate a fresh boot for the service restart test. */
    usb_app = 0;
    menu_label = NULL;
    memcpy(current, orig, sizeof(orig));
}

static void test_usb_language(void)
{
    assert(change_language && menu_label && !strcmp(menu_label, "USB 网卡 (SDB)"));
    assert(!strcmp(usb_text->status[USB_WAIT_HOST], "等待电脑连接"));
    assert(!strcmp(usb_text->back, "返回并关闭"));

    usb_status(USB_WAIT_HOST);
    change_language("de", PILOT_UI_LANG_DE, NULL);
    assert(!strcmp(menu_label, "USB-Netzwerk (SDB)") && !strcmp(menu_label, usb_text->title));
    assert(!strcmp(usb_text->status[USB_WAIT_HOST], "Warte auf Computer"));
    assert(!strcmp(usb_text->back, "Zurück und schließen"));
    assert(!strcmp(usb_text->host, "PC-IP   192.168.77.1/30"));
    assert(usb_current() == USB_WAIT_HOST && !usb_requested);

    change_language("en", PILOT_UI_LANG_EN, NULL);
    assert(!strcmp(menu_label, "USB Ethernet (SDB)"));
    assert(!strcmp(usb_text->status[USB_BUSY], "USB controller busy"));
    assert(!strcmp(usb_text->back, "Back and close"));
    change_language("zh", PILOT_UI_LANG_ZH, NULL);
    assert(!strcmp(menu_label, "USB 网卡 (SDB)"));
    change_language("unknown", -1, NULL);
    assert(!strcmp(menu_label, "USB Ethernet (SDB)"));
    assert(usb_current() == USB_WAIT_HOST && !usb_requested);
    usb_status(USB_IDLE);

    for (int lang = 0; lang < PILOT_UI_LANG_COUNT; ++lang) {
        const struct usb_strings *text = &usb_strings[lang];
        assert(text->title && strlen(text->title) <= 63 && text->back && text->host);
        for (int stage = USB_STARTING; stage <= USB_INACTIVE; ++stage)
            assert(text->status[stage] && text->status[stage][0]);
    }
}

static void poll_now(struct usb_session *session)
{
    session->next_check = 0;
    usb_dialog_poll(session);
}

static void test_boot_power_handoff(void)
{
    struct usb_session session = {0};
    cable = 1;
    busy = 2;
    core_handle = tmpfile();
    assert(core_handle);
    usb_status(USB_STARTING);
    usb_requested = 1;
    usb_dialog_poll(&session);
    assert(!power_stops && !loaded && session.handoff_after);
    session.handoff_after = 1;
    poll_now(&session);   /* No bus-power handle: leave the owner alone. */
    assert(!power_stops && !loaded);
    power_handle = tmpfile();
    assert(power_handle);
    storage = 1;
    session.handoff_after = 1;
    poll_now(&session);
    assert(!power_stops && !loaded);
    storage = 0;
    stop_error = 1;
    session.handoff_after = 1;
    poll_now(&session);
    poll_now(&session);
    assert(power_stops == 1 && !loaded && busy && !session.handoff_after);
    usb_stop_dialog();
    usb_dialog_poll(&session);
    assert(!session.deadline);

    stop_error = 0;
    usb_status(USB_STARTING);
    usb_requested = 1;
    usb_dialog_poll(&session);
    assert(power_stops == 1 && !loaded);
    session.handoff_after = 1;
    poll_now(&session);
    assert(power_stops == 2 && !busy && !loaded);
    poll_now(&session);
    assert(loaded == 4 && !removed && usb_current() == USB_WAIT_HOST);
    usb_stop_dialog();
    usb_dialog_poll(&session);
    assert(removed == loaded && !session.count);
    fclose(power_handle);
    fclose(core_handle);
    power_handle = core_handle = NULL;
    loaded = removed = configured = 0;
}

static void test_usb_dialog(void)
{
    struct usb_session session = {0};
    cable = 1;
    usb_dialog_poll(&session);
    assert(!loaded && !session.deadline);
    assert(usb_vbus_generation() == 4);
    usb_status(USB_STARTING);
    busy = usb_requested = 1;
    usb_dialog_poll(&session);
    assert(!loaded && session.deadline && !usb_requested);
    session.deadline = 1;
    poll_now(&session);
    assert(!loaded && !session.deadline && usb_current() == USB_BUSY);

    usb_status(USB_STARTING);
    usb_requested = 1;
    usb_dialog_poll(&session);
    session.next_check = 0;
    cable = 0;
    usb_dialog_poll(&session);
    assert(!loaded && !session.deadline && usb_current() == USB_NO_CABLE);

    usb_status(USB_STARTING);
    cable = usb_requested = 1;
    usb_dialog_poll(&session);
    busy = 0;
    fail_load = 1;
    poll_now(&session);
    assert(loaded == 3 && removed == loaded && !configured && !session.count);
    assert(usb_current() == USB_BUSY);
    loaded = removed = fail_load = 0;
    usb_status(USB_STARTING);
    usb_requested = 1;
    poll_now(&session);
    assert(loaded == 4 && !removed && session.phase == USB_BOUND && !session.deadline);
    assert(usb_current() == USB_WAIT_HOST);
    poll_now(&session);
    assert(configured == 1 && loaded == 4 && usb_current() == USB_LINK_UP);
    ++vbus_events;
    poll_now(&session);
    assert(removed == loaded && !session.count && session.phase == USB_UNBOUND);
    assert(usb_current() == USB_NO_CABLE);
    loaded = removed = configured = 0;

    stock_loaded = 1;
    usb_status(USB_STARTING);
    usb_requested = 1;
    usb_dialog_poll(&session);
    assert(usb_current() == USB_WAIT_HOST && loaded == 3);
    usb_stop_dialog();
    usb_publish(USB_LINK_UP);
    usb_dialog_poll(&session);
    assert(usb_current() == USB_IDLE && !usb_requested && !session.count);
    assert(removed == loaded && cable);
    stock_loaded = loaded = removed = configured = 0;
}

static void test_usb_auto_ecm_ncm(void)
{
    struct usb_session s = {0};
    cable = no_carrier = no_host = 1;
    usb_status(USB_STARTING);
    usb_requested = 1;
    usb_dialog_poll(&s);
    assert(s.count == 4 && s.protocol == USB_TRY_ECM && !s.fallback_at);
    s.fallback_at = 1;
    poll_now(&s);
    assert(!removed && s.protocol == USB_TRY_ECM && !s.fallback_at); /* No host yet. */
    no_host = 0;
    poll_now(&s);
    assert(s.fallback_at > 1 && !removed);
    s.fallback_at = 1;
    poll_now(&s);
    assert(removed == 4 && !s.count && s.protocol == USB_USE_NCM && s.phase == USB_BINDING);
    assert(!s.handoff_after && usb_current() == USB_STARTING);
    expected_images = usb_ncm;
    poll_now(&s);
    assert(loaded == 8 && s.count == 4 && s.protocol == USB_USE_NCM && !s.fallback_at);
    assert(configured == 2 && usb_current() == USB_WAIT_HOST);
    poll_now(&s);
    assert(removed == 4 && s.count == 4); /* No loop on a slow NCM host. */
    no_carrier = 0;
    poll_now(&s);
    assert(usb_current() == USB_LINK_UP);
    usb_stop_dialog();
    usb_dialog_poll(&s);
    assert(removed == loaded && !s.count);

    expected_images = usb_ecm;
    usb_status(USB_STARTING);
    usb_requested = 1;
    usb_dialog_poll(&s);
    assert(s.protocol == USB_TRY_ECM && !s.fallback_at && s.count == 4);
    s.fallback_at = 1;
    poll_now(&s);
    assert(usb_current() == USB_LINK_UP && !s.fallback_at);
    no_carrier = 1;
    poll_now(&s);
    assert(s.protocol == USB_KEEP_ECM && s.count == 4 && !s.fallback_at);
    usb_stop_dialog();
    usb_dialog_poll(&s);
    assert(removed == loaded && !s.count);
    loaded = removed = configured = no_carrier = 0;
}

static void test_usb_release_retry(void)
{
    struct usb_session session = {0};
    cable = usb_requested = 1;
    usb_status(USB_STARTING);
    usb_dialog_poll(&session);
    assert(session.phase == USB_BOUND && loaded == 4);

    fail_unload = 1;
    usb_stop_dialog();
    usb_dialog_poll(&session);
    assert(session.phase == USB_RELEASING && session.count == 4 && !removed);
    usb_status(USB_STARTING);
    usb_requested = 1;
    usb_dialog_poll(&session);
    assert(usb_current() == USB_BUSY && loaded == 4 && !removed);

    fail_unload = 0;
    poll_now(&session);
    assert(session.phase == USB_UNBOUND && removed == loaded);
    usb_stop_dialog();
    usb_dialog_poll(&session);
    loaded = removed = configured = 0;
}

static void test_usb_cancel_fallback(void)
{
    struct usb_session session = {0};
    cable = no_carrier = usb_requested = 1;
    usb_status(USB_STARTING);
    usb_dialog_poll(&session);
    session.fallback_at = 1;
    poll_now(&session);
    assert(session.phase == USB_BINDING && session.protocol == USB_USE_NCM);

    usb_stop_dialog();
    usb_dialog_poll(&session);
    poll_now(&session);
    assert(session.phase == USB_UNBOUND && loaded == 4 && removed == loaded);
    assert(usb_current() == USB_IDLE);
    /* A quick close/reopen can overwrite the close request before a poll. */
    usb_status(USB_STARTING);
    usb_requested = 1;
    usb_dialog_poll(&session);
    session.fallback_at = 1;
    poll_now(&session);
    assert(session.protocol == USB_USE_NCM && session.phase == USB_BINDING);
    usb_stop_dialog();
    usb_status(USB_STARTING);
    usb_requested = 1;
    usb_dialog_poll(&session);
    assert(session.protocol == USB_TRY_ECM && session.phase == USB_BOUND);
    usb_stop_dialog();
    usb_dialog_poll(&session);
    assert(loaded == removed && configured == 3);
    no_carrier = loaded = removed = configured = 0;
}

static void test_wifi_policy(const PilotApi *api)
{
    struct usb_wifi_pause pause = {0};
    strcpy(config, "token=fixture\nssid=old\npsk=oldpass\n");
    assert(reload_sdb_config(api->file));
    g_wifi_started = wlan_up = g_tried_bringup = 1;
    g_system_wifi = 0;
    usb_pause_wifi(&pause);
    assert(pause.paused && !pause.restore_system && !wlan_up && !g_wifi_started);
    strcpy(config, "token=other\nwifi_mode=2\nallow_exec=1\n");
    assert(usb_resume_wifi(&pause, api->file));
    assert(!wlan_up && g_wifi_mode == 2 && g_system_wifi && g_tried_bringup);
    assert(!strcmp(g_token, "fixture") && !g_allow_exec);
    wlan_up = 1;
    usb_pause_wifi(&pause);
    assert(pause.restore_system && !wlan_up);
    assert(usb_resume_wifi(&pause, api->file) && wlan_up);
    wlan_up = 0;
    usb_pause_wifi(&pause);
    strcpy(config, "token=fixture\nssid=new\npsk=newpass\nwifi_mode=1\n");
    assert(usb_resume_wifi(&pause, api->file));
    assert(!g_system_wifi && !g_tried_bringup && g_wifi_mode == 1);
    assert(!strcmp(g_ssid, "new") && !strcmp(g_psk, "newpass"));
    usb_pause_wifi(&pause);
    strcpy(config, "token=fixture\n");
    assert(usb_resume_wifi(&pause, api->file));
    usb_pause_wifi(&pause);
    strcpy(config, "wifi_mode=1\n");
    assert(!usb_resume_wifi(&pause, api->file) && !wlan_up);
}

static void test_usb_shared_listener(const PilotApi *api)
{
    strcpy(config, "token=fixture\nwifi_mode=2\n");
    assert(reload_sdb_config(api->file));
    pthread_t listener, watcher;
    wlan_up = 1;
    assert(!pthread_create(&watcher, NULL, monitor, (void *)api));
    assert(!pthread_create(&listener, NULL, sdb_server, (void *)api));
    for (int i = 0; i < 200 && !usb_listener_ready(); ++i)
        usleep(10000);
    assert(usb_listener_ready());
    usb_status(USB_STARTING);
    __atomic_store_n(&usb_requested, 1, __ATOMIC_RELEASE);
    for (int i = 0; i < 200 && usb_current() == USB_STARTING; ++i) usleep(10000);
    assert(usb_current() == USB_WAIT_HOST || usb_current() == USB_LINK_UP);
    for (int i = 0; i < 250 && __atomic_load_n(&wlan_up, __ATOMIC_ACQUIRE); ++i)
        usleep(10000);
    assert(usb_link_up() && !__atomic_load_n(&wlan_up, __ATOMIC_ACQUIRE));
    assert(system("SDB_TOKEN=fixture python3 /pilot/tools/sdb.py 127.0.0.1 ping") == 0);
    assert(system("SDB_TOKEN=wrong python3 /pilot/tools/sdb.py 127.0.0.1 ping >/dev/null 2>&1") != 0);
    usb_stop_dialog();
    for (int i = 0; i < 250 && !__atomic_load_n(&wlan_up, __ATOMIC_ACQUIRE); ++i)
        usleep(10000);
    assert(!usb_link_up() && __atomic_load_n(&wlan_up, __ATOMIC_ACQUIRE));
    assert(system("SDB_TOKEN=fixture python3 /pilot/tools/sdb.py 127.0.0.1 ping") == 0);
    __atomic_store_n(&g_service_stop, 1, __ATOMIC_RELEASE);
    pthread_join(listener, NULL);
    pthread_join(watcher, NULL);
    wlan_up = 0;
    assert(!usb_listener_ready() && removed == loaded && configured == 1);
    __atomic_store_n(&g_service_stop, 0, __ATOMIC_RELEASE);
    loaded = removed = configured = 0;
}

int main(void)
{
    PilotFileApi file = {.struct_size = sizeof(file), .read_bytes = read_conf, .write_bytes = write_conf};
    PilotApi api = {.abi_version = PILOT_ABI_VERSION, .struct_size = sizeof(api), .file = &file};
    g_api = &api;
    test_usb_layout();
    test_boot_power_handoff();
    test_usb_dialog();
    test_usb_auto_ecm_ncm();
    test_usb_release_retry();
    test_usb_cancel_fallback();
    test_wifi_policy(&api);
    test_usb_shared_listener(&api);
    /* Startup and restart must not claim USB before a menu selection. */
    strcpy(config, "wifi_mode=2\n");
    assert(!reload_sdb_config(&file));
    assert(g_conf_ready && !strcmp(g_token, "fixture"));
    strcpy(config, "token=fixture\nwifi_mode=2\n");
    api.memory_read = read_fw;
    api.memory_patch = patch_fw;
    assert(!usb_app && !menu_label);
    assert(pilot_module_init(&api) == PILOT_STATUS_OK);
    assert(usb_app == base && menu_label);
    test_usb_language();
    fclose(firmware);
    assert(SDB_OPTION_COUNT == 6 && g_service_thread_mask == 7u);
    assert(!loaded && !configured);
    sdb_save_config();
    assert(strstr(config, "wifi_mode=2\n") && strstr(config, "token=fixture\n"));
    sdb_restart_worker(NULL);
    assert(g_service_thread_mask == 7u && !loaded && !configured);
    sdb_stop_services();
    puts("USB ECM/NCM auto-select, localized dialog, rollback, Wi-Fi recovery, authenticated loopback: pass");
}
