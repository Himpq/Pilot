/* SPDX-License-Identifier: MIT
 * Real SDB listener and CLI on loopback, fake USB subsystem. */
#define SDB_HOST_TEST
#include "../pilot_sdb.c"
#include <assert.h>

static char config[1024];
static int busy, loaded, removed, fail_load, device_bound, stock_loaded;
static int cable;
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
    if (strcmp(path, "/proc/interrupts")) return __real_fopen(path, mode);
    static char row[256];
    int n = snprintf(row, sizeof(row),
                     "99: 3 0 0 0 GIC-0 99 Edge vbus1\n"
                     "100: 1 2 0 %u GIC-0 100 Edge vbus0\n", vbus_events);
    return fmemopen(row, n, "r");
}

int __wrap_open(const char *path, int flags, ...)
{
    if (!strcmp(path, "/sys/class/udc/mock/uevent")) path = busy ? "occupied" : "free";
    else if (!strcmp(path, "/sys/class/extcon/extcon0/state"))
        path = cable ? "connected" : "disconnected";
    else if (!strcmp(path, "/sys/class/net/usb0/address")) path = "address";
    else if (!strcmp(path, "/sys/class/net/usb0/carrier")) path = "carrier";
    else if (!strcmp(path, "/usr/kmod/libcomposite.ko")) path = "/dev/null";
    else assert(!strcmp(path, "/dev/urandom"));
    return __real_open(path, flags);
}

long __wrap_syscall(long nr, ...)
{
    va_list ap;
    va_start(ap, nr);
    if (nr == SYS_finit_module) {
        assert(!stock_loaded && loaded == 0);
        loaded++;
    } else if (nr == SYS_init_module) {
        int i = loaded - !stock_loaded;
        assert(i >= 0 && i < 3);
        assert(va_arg(ap, const unsigned char *) == usb_ecm[i].data);
        assert(va_arg(ap, size_t) == usb_ecm[i].size);
        assert(!strcmp(va_arg(ap, const char *), i == 2 ? USB_SDB_PARAMS : ""));
        if (fail_load && i == 2) {
            va_end(ap);
            errno = EBUSY;
            return -1;
        }
        loaded++;
    } else {
        assert(nr == SYS_delete_module && removed < loaded);
        int i = loaded - ++removed - !stock_loaded;
        assert(!strcmp(va_arg(ap, const char *), i < 0 ? "libcomposite" : usb_ecm[i].name));
        assert(va_arg(ap, int) == O_NONBLOCK);
    }
    va_end(ap);
    return 0;
}

int __wrap_ioctl(int fd, unsigned long cmd, ...)
{
    (void)fd;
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
    else assert(cmd == SIOCSIFFLAGS && (req->ifr_flags & IFF_UP));
    return 0;
}

int __real_setsockopt(int, int, int, const void *, socklen_t);
int __wrap_setsockopt(int fd, int level, int opt, const void *data, socklen_t len)
{
    if (level == SOL_SOCKET && opt == SO_BINDTODEVICE) {
        assert(!strcmp(data, "usb0"));
        device_bound++;
        return 0;
    }
    return __real_setsockopt(fd, level, opt, data, len);
}

int __real_bind(int, const struct sockaddr *, socklen_t);
int __wrap_bind(int fd, const struct sockaddr *addr, socklen_t len)
{
    struct sockaddr_in a;
    assert(len == sizeof(a));
    memcpy(&a, addr, sizeof(a));
    assert(ntohs(a.sin_port) == SDB_DISCOVER_PORT || ntohs(a.sin_port) == SDB_PORT);
    assert(a.sin_addr.s_addr == htonl(INADDR_ANY) && !device_bound);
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
static int label_installed;

int __wrap_dl_iterate_phdr(int (*visit)(struct dl_phdr_info *, size_t, void *), void *arg)
{
    struct dl_phdr_info app = {.dlpi_name = "/appFw.so", .dlpi_addr = base};
    return visit(&app, sizeof(app), arg);
}

PilotStatus pilot_ui_set_rid_override_v1(uint32_t rid, const char *text)
{
    assert(rid == USB_RID && (!text || !strcmp(text, "USB 网卡 (SDB)")));
    label_installed = !!text;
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
        assert(!usb_app && !label_installed && !memcmp(current, orig, sizeof(orig)));
    }
    fail_slot = 0;
    assert(usb_menu_install(&api, base) && label_installed);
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
    label_installed = 0;
    memcpy(current, orig, sizeof(orig));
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
    session.next_check = 0;
    session.deadline = 1;
    usb_dialog_poll(&session);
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
    session.next_check = 0;
    usb_dialog_poll(&session);
    assert(loaded == 3 && removed == loaded && !device_bound && !session.count);
    assert(usb_current() == USB_BUSY);
    loaded = removed = fail_load = 0;
    usb_status(USB_STARTING);
    usb_requested = 1;
    session.next_check = 0;
    usb_dialog_poll(&session);
    assert(loaded == 4 && !removed && g_usb_attached && !session.deadline);
    assert(usb_current() == USB_WAIT_HOST);
    usb_requested = 1;
    usb_dialog_poll(&session);
    assert(device_bound == 1 && loaded == 4 && usb_current() == USB_LINK_UP);
    ++vbus_events;
    session.next_check = 0;
    usb_dialog_poll(&session);
    assert(removed == loaded && !session.count && !g_usb_attached);
    assert(usb_current() == USB_NO_CABLE);
    loaded = removed = device_bound = 0;

    stock_loaded = 1;
    usb_status(USB_STARTING);
    usb_requested = 1;
    usb_dialog_poll(&session);
    assert(usb_current() == USB_WAIT_HOST && loaded == 3);
    usb_stop_dialog();
    usb_publish(USB_LINK_UP);
    usb_dialog_poll(&session);
    assert(usb_current() == USB_IDLE && !usb_requested && !session.count);
    assert(removed == loaded && !g_usb_attached && cable);
    stock_loaded = loaded = removed = device_bound = 0;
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
    strcpy(config, "token=fixture\nusb_mode=ecm\n");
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
    for (int i = 0; i < 200 && __atomic_load_n(&g_usb_attached, __ATOMIC_ACQUIRE); ++i)
        usleep(10000);
    assert(!__atomic_load_n(&g_usb_attached, __ATOMIC_ACQUIRE));
    for (int i = 0; i < 250 && !__atomic_load_n(&wlan_up, __ATOMIC_ACQUIRE); ++i)
        usleep(10000);
    assert(!usb_link_up() && __atomic_load_n(&wlan_up, __ATOMIC_ACQUIRE));
    assert(system("SDB_TOKEN=fixture python3 /pilot/tools/sdb.py 127.0.0.1 ping") == 0);
    __atomic_store_n(&g_service_stop, 1, __ATOMIC_RELEASE);
    pthread_join(listener, NULL);
    pthread_join(watcher, NULL);
    wlan_up = 0;
    assert(!usb_listener_ready() && removed == loaded && device_bound == 1);
    __atomic_store_n(&g_service_stop, 0, __ATOMIC_RELEASE);
    loaded = removed = device_bound = 0;
}

int main(void)
{
    PilotFileApi file = {.struct_size = sizeof(file), .read_bytes = read_conf, .write_bytes = write_conf};
    PilotApi api = {.abi_version = PILOT_ABI_VERSION, .struct_size = sizeof(api), .file = &file};
    g_api = &api;
    test_usb_layout();
    test_usb_dialog();
    test_wifi_policy(&api);
    test_usb_shared_listener(&api);
    /* Old settings must still allow normal startup without claiming USB. */
    strcpy(config, "usb_mode=ecm\n");
    assert(!reload_sdb_config(&file));
    assert(g_conf_ready && !strcmp(g_token, "fixture"));
    strcpy(config, "token=fixture\nusb_mode=ncm\nwifi_mode=2\n");
    api.memory_read = read_fw;
    api.memory_patch = patch_fw;
    assert(!usb_app && !label_installed);
    assert(pilot_module_init(&api) == PILOT_STATUS_OK);
    assert(usb_app == base && label_installed);
    fclose(firmware);
    assert(SDB_OPTION_COUNT == 6 && g_service_thread_mask == 7u);
    assert(!loaded && !device_bound);
    sdb_save_config();
    assert(!strstr(config, "usb_mode=") && strstr(config, "token=fixture\n"));
    strcpy(config, "token=fixture\nwifi_mode=2\nusb_mode=ecm\n");
    sdb_restart_worker(NULL);
    assert(g_service_thread_mask == 7u && !loaded && !device_bound);
    sdb_stop_services();
    puts("USB ECM dialog, rollback, legacy config, authenticated loopback: pass");
}
