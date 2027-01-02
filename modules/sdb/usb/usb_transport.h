/* SPDX-License-Identifier: MIT
 * SDB service integration. The TCP worker owns USB, the monitor owns Wi-Fi. */
#ifndef PILOT_SDB_USB_TRANSPORT_H
#define PILOT_SDB_USB_TRANSPORT_H
#include "sdb_usb.h"

#define USB_SDB_ENDPOINT USB_SDB_IP ":" USB_PORT_TEXT(SDB_PORT)
#define USB_PORT_TEXT(port) USB_PORT_STRING(port)
#define USB_PORT_STRING(port) #port

/* Published by the listener after bind/listen. UI callbacks can outlive a restart. */
static int g_usb_listener_ready;

static int usb_listener_ready(void)
{
    return __atomic_load_n(&g_usb_listener_ready, __ATOMIC_ACQUIRE);
}

static int g_usb_attached;
static int g_usb_link;

static int usb_link_up(void)
{
    return __atomic_load_n(&g_usb_link, __ATOMIC_ACQUIRE);
}

#include "usb_menu.h"

static int usb_carrier_up(void)
{
    char state[16];
    return !usb_read("/sys/class/net/" USB_SDB_NET "/carrier", state, sizeof(state)) && state[0] == '1';
}

/* Keep the authenticated listener running across interface transitions. */
static void usb_dialog_poll(struct usb_session *session)
{
    int requested = __atomic_exchange_n(&usb_requested, 0, __ATOMIC_ACQ_REL);
    if (requested < 0) {
        session->deadline = 0;
        __atomic_store_n(&g_usb_attached, 0, __ATOMIC_RELEASE);
        usb_release(session);
        sdb_logf("SDB_USB closed");
        return;
    }
    if (!requested && !session->deadline && !session->count) return;
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts)) return;
    uint64_t now = (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
    if (!requested && now < session->next_check) return;
    session->next_check = now + (session->count ? 500 : 200);
    uint64_t vbus = usb_vbus_generation();
    if (requested && session->count && session->vbus && vbus && session->vbus != vbus) {
        __atomic_store_n(&g_usb_attached, 0, __ATOMIC_RELEASE);
        usb_release(session);
    }
    if (requested && !session->count) {
        session->vbus = vbus;
        session->deadline = now + 6000;
        sdb_logf("SDB_USB selected focus=%x", __atomic_load_n(&usb_focus_model, __ATOMIC_ACQUIRE));
    }
    char state[256];
    if ((session->vbus && vbus && session->vbus != vbus) ||
        usb_read("/sys/class/extcon/extcon0/state", state, sizeof(state)) ||
        (strncmp(state, "USB=1\n", 6) && !strstr(state, "\nUSB=1\n"))) {
        session->deadline = 0;
        __atomic_store_n(&g_usb_attached, 0, __ATOMIC_RELEASE);
        usb_publish(USB_NO_CABLE);
        usb_release(session);
        sdb_logf("SDB_USB detached vbus=%lu", (unsigned long)vbus);
        return;
    }
    if (session->count) {
        usb_publish(usb_carrier_up() ? USB_LINK_UP : USB_WAIT_HOST);
        return;
    }
    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    int rc = fd < 0 ? -1 : usb_prepare(fd, session);
    int error = errno;
    if (fd >= 0) close(fd);
    if (rc && !session->count && error == EBUSY && now < session->deadline) return;
    session->deadline = 0;
    if (rc) {
        usb_release(session);
        usb_publish(error == EBUSY ? USB_BUSY : USB_ERROR);
        sdb_logf("SDB_USB attach failed errno=%d", error);
        return;
    }
    __atomic_store_n(&g_usb_attached, 1, __ATOMIC_RELEASE);
    usb_publish(USB_WAIT_HOST);
    sdb_logf("SDB_USB attached " USB_SDB_IP " vbus=%lu", (unsigned long)vbus);
}

/* The TCP worker owns the gadget for the entire listener lifetime. */
static void usb_listener_poll(struct usb_session *session)
{
    usb_dialog_poll(session);
    __atomic_store_n(&g_usb_link, usb_current() == USB_LINK_UP, __ATOMIC_RELEASE);
}

static void usb_listener_stop(struct usb_session *session)
{
    __atomic_store_n(&g_usb_link, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&g_usb_listener_ready, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&usb_requested, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&g_usb_attached, 0, __ATOMIC_RELEASE);
    usb_publish(USB_INACTIVE);
    usb_release(session);
}

/* The Wi-Fi monitor is the sole owner of handover. Do not block accept()
 * on supplicant shutdown, DHCP or SD access. */
struct usb_wifi_pause {
    int paused;
    int restore_system;
};

static int usb_wifi_iface_up(void)
{
    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return 0;
    struct ifreq req = {.ifr_name = DEVICE};
    int up = ioctl(fd, SIOCGIFFLAGS, &req) == 0 && (req.ifr_flags & IFF_UP);
    close(fd);
    return up;
}

static void usb_pause_wifi(struct usb_wifi_pause *pause)
{
    int owned = __atomic_exchange_n(&g_wifi_started, 0, __ATOMIC_ACQ_REL) &&
                !__atomic_load_n(&g_system_wifi, __ATOMIC_ACQUIRE);
    pause->paused = 1;
    /* Never terminate a system-owned supplicant. Restore its interface only
     * if this transition actually took it down. */
    int up = usb_wifi_iface_up();
    int stopped = 1;
    if (owned) {
        int rc = pilot_wifi_stop_sta(DEVICE, CONTROL, &g_sdb_wpa_pid, &g_sdb_dhcp_pid);
        stopped = (rc & 4) != 0;
        sdb_logf("SDB_USB wifi stop_sta=%d", rc);
    } else {
        (void)pilot_wifi_stop_pid(&g_sdb_dhcp_pid);
        if (up) {
            stopped = pilot_wifi_set_iface_up(DEVICE, 0);
            pause->restore_system = stopped;
        }
    }
    __atomic_store_n(&g_system_wifi, 0, __ATOMIC_RELEASE);
    sdb_reset_wifi_timers(1);
    sdb_logf("SDB_USB wifi paused owned=%d up=%d stopped=%d", owned, up, stopped);
}

/* Returns true when the normal Wi-Fi monitor should run. A missing or
 * invalid configuration cannot silently bring a saved network back up. */
static int usb_resume_wifi(struct usb_wifi_pause *pause, const PilotFileApi *file)
{
    struct sdb_config cfg;
    int valid = file && read_sdb_config(file, &cfg);
    int system = pause->restore_system;
    *pause = (struct usb_wifi_pause){0};
    if (system && !__atomic_load_n(&g_shutting_down, __ATOMIC_ACQUIRE))
        sdb_logf("SDB_USB system interface restored=%d", pilot_wifi_set_iface_up(DEVICE, 1));
    if (!valid) {
        sdb_logf("SDB_USB wifi skipped: invalid wifi.conf");
        return 0;
    }
    pthread_mutex_lock(&g_wifi_config_lock);
    sdb_apply_wifi_config(&cfg);
    pthread_mutex_unlock(&g_wifi_config_lock);
    /* Give an existing system connection back to its owner. In system-only
     * mode never start a private supplicant or DHCP client. */
    int use_system = cfg.wifi_mode == 2 || (system && cfg.wifi_mode == 0);
    __atomic_store_n(&g_system_wifi, use_system, __ATOMIC_RELEASE);
    __atomic_store_n(&g_tried_bringup, use_system, __ATOMIC_RELEASE);
    sdb_logf("SDB_USB wifi resume mode=%d system=%d", cfg.wifi_mode, use_system);
    return 1;
}

#endif
