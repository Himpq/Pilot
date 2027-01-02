/* SPDX-License-Identifier: MIT
 * SDB Wi-Fi handover. */
#ifndef PILOT_SDB_USB_WIFI_H
#define PILOT_SDB_USB_WIFI_H

/* The Wi-Fi monitor is the sole owner of handover. Do not block accept()
 * on supplicant shutdown, DHCP or SD access. */
struct usb_wifi_pause {
    int paused;
    int blocked;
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
    int stopped = 1;
    if (owned) {
        int rc = pilot_wifi_stop_sta(DEVICE, CONTROL, &g_sdb_wpa_pid, &g_sdb_dhcp_pid);
        stopped = (rc & 4) != 0;
        sdb_logf("SDB_USB wifi stop_sta=%d", rc);
    } else {
        (void)pilot_wifi_stop_pid(&g_sdb_dhcp_pid);
        if (usb_wifi_iface_up()) {
            stopped = pilot_wifi_set_iface_up(DEVICE, 0);
            pause->restore_system = stopped;
        }
    }
    __atomic_store_n(&g_system_wifi, 0, __ATOMIC_RELEASE);
    sdb_reset_wifi_timers(1);
    sdb_logf("SDB_USB wifi paused owned=%d stopped=%d", owned, stopped);
}

/* Returns true when the normal Wi-Fi monitor should run. A missing or
 * invalid configuration cannot silently bring a saved network back up. */
static int usb_resume_wifi(struct usb_wifi_pause *pause, const PilotFileApi *file)
{
    struct sdb_config cfg;
    int system = pause->restore_system;
    *pause = (struct usb_wifi_pause){0};
    if (system && !__atomic_load_n(&g_shutting_down, __ATOMIC_ACQUIRE))
        sdb_logf("SDB_USB system interface restored=%d", pilot_wifi_set_iface_up(DEVICE, 1));
    pthread_mutex_lock(&g_wifi_config_lock);
    int valid = file && read_sdb_config(file, &cfg);
    if (valid) sdb_apply_wifi_config(&cfg);
    pthread_mutex_unlock(&g_wifi_config_lock);
    if (!valid) {
        sdb_logf("SDB_USB wifi skipped: invalid wifi.conf");
        return 0;
    }
    /* Give an existing system connection back to its owner. In system-only
     * mode never start a private supplicant or DHCP client. */
    int use_system = cfg.wifi_mode == 2 || (system && cfg.wifi_mode == 0);
    __atomic_store_n(&g_system_wifi, use_system, __ATOMIC_RELEASE);
    __atomic_store_n(&g_tried_bringup, use_system, __ATOMIC_RELEASE);
    sdb_logf("SDB_USB wifi resume mode=%d system=%d", cfg.wifi_mode, use_system);
    return 1;
}

/* Skip a stale update if the USB link changes during Wi-Fi recovery. */
static int usb_describe_link(struct usb_wifi_pause *pause, char *text, size_t size)
{
    if (usb_link_up()) {
        if (!pause->paused) usb_pause_wifi(pause);
        snprintf(text, size, "USB " USB_SDB_ENDPOINT " [LOCK]");
        return 1;
    }
    if (pause->paused)
        pause->blocked = !usb_resume_wifi(pause, g_api ? g_api->file : NULL);
    if (usb_link_up() || sdb_service_stopping()) return 0;
    if (pause->blocked) {
        snprintf(text, size, "Wi-Fi paused");
    } else if (__atomic_load_n(&g_system_wifi, __ATOMIC_ACQUIRE) ||
               __atomic_load_n(&g_wifi_mode, __ATOMIC_ACQUIRE) == 2) {
        char address[64];
        wlan_address(address, sizeof(address));
        snprintf(text, size, "System Wi-Fi %.40s [LOCK]", address);
    } else {
        describe(text, size);
    }
    return 1;
}

#endif
