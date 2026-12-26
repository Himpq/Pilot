/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot
 * Research: https://github.com/Himpq/FireHydrant (see Pilot NOTICE.md)
 */
#ifndef PILOT_SHARE_CS_P2P_H
#define PILOT_SHARE_CS_P2P_H

#include "hardware/pilot_wifi_d.h"
#include <arpa/inet.h>
#include <errno.h>
#include <net/if.h>
#include <netinet/in.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

#define CS_CTRL_PATH PILOT_WIFI_DEFAULT_CTRL_PATH
#define CS_HOST_IP   "192.168.49.1"
#define CS_PEER_IP   "192.168.49.2"

typedef struct {
    char ifname[IFNAMSIZ];
    char ssid[33];
    char psk[66];
    char mac[18];
    int  port;
    int  dhcp_fd;
    int  listen_fd;
} CsP2pGroup;

static inline int cs_p2p_lookup(char *name)
{
    char buf[512];
    if (!pilot_wifi_wpa_request(CS_CTRL_PATH, "INTERFACES", buf, sizeof(buf))) return EIO;
    return pilot_wifi_d_find_group(buf, name);
}

static inline int cs_p2p_get_field(const char *reply, const char *key, char *dest, size_t cap)
{
    size_t len = strlen(key);
    for (const char *s = reply; s && *s; ) {
        size_t n = strcspn(s, "\n");
        if (n > len && !strncmp(s, key, len) && n - len < cap) {
            memcpy(dest, s + len, n - len);
            dest[n - len] = '\0';
            return 1;
        }
        s += n;
        if (*s) ++s;
    }
    return 0;
}

static inline int cs_p2p_configure_ip(const char *ifname)
{
    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return 0;
    struct ifreq req;
    memset(&req, 0, sizeof(req));
    snprintf(req.ifr_name, sizeof(req.ifr_name), "%s", ifname);
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = inet_addr(CS_HOST_IP);
    memcpy(&req.ifr_addr, &addr, sizeof(addr));
    int ok = (ioctl(fd, SIOCSIFADDR, &req) == 0);
    addr.sin_addr.s_addr = inet_addr("255.255.255.0");
    memcpy(&req.ifr_netmask, &addr, sizeof(addr));
    ok = ok && (ioctl(fd, SIOCSIFNETMASK, &req) == 0);
    close(fd);
    return ok;
}

static inline int cs_p2p_bind(const char *ifname, int type, int port)
{
    int fd = socket(AF_INET, type | SOCK_CLOEXEC, 0), yes = 1;
    if (fd < 0) return -1;
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    if (type == SOCK_STREAM) addr.sin_addr.s_addr = inet_addr(CS_HOST_IP);
    if (setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, ifname, (socklen_t)strlen(ifname) + 1) ||
        (type == SOCK_DGRAM && setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &yes, sizeof(yes))) ||
        bind(fd, (struct sockaddr *)&addr, sizeof(addr)) ||
        (type == SOCK_STREAM && listen(fd, 4))) {
        close(fd);
        return -1;
    }
    return fd;
}

static inline int cs_p2p_stop(CsP2pGroup *g)
{
    if (!g) return 0;
    if (g->listen_fd >= 0) { close(g->listen_fd); g->listen_fd = -1; }
    if (g->dhcp_fd >= 0) { close(g->dhcp_fd); g->dhcp_fd = -1; }
    if (!g->ifname[0]) return 0;
    int rc = pilot_wifi_d_remove(CS_CTRL_PATH, g->ifname);
    for (int i = 0; i < 60; ++i) {
        usleep(30000);
        if (!if_nametoindex(g->ifname)) { g->ifname[0] = '\0'; rc = 0; break; }
    }
    if (pilot_wifi_brcm_available()) {
        if (system("/usr/bin/wl -i wlan0 mchan_bw 50 >/dev/null 2>&1; /usr/bin/wl -i wlan0 mchan_algo 0 >/dev/null 2>&1") != 0) {}
    }
    return g->ifname[0] ? (rc ? rc : EBUSY) : 0;
}

static inline int cs_p2p_bss_is_up(const char *ifname)
{
    if (!pilot_wifi_brcm_available() || !pilot_wifi_is_safe_token(ifname, 16))
        return 1;
    char cmd[96], buf[32] = {0};
    snprintf(cmd, sizeof(cmd), "%s -i %s bss 2>/dev/null", PILOT_WIFI_BRCM_WL_BIN, ifname);
    FILE *fp = popen(cmd, "r");
    if (!fp) return 1;
    size_t n = fread(buf, 1, sizeof(buf) - 1, fp);
    (void)pclose(fp);
    buf[n] = '\0';
    return strncmp(buf, "up", 2) == 0;
}

static inline int cs_p2p_start(CsP2pGroup *g)
{
    memset(g, 0, sizeof(*g));
    g->dhcp_fd = -1;
    g->listen_fd = -1;

    char current[IFNAMSIZ] = {0}, path[128], reply[4096];
    PilotWifiDStatus sta;
    memset(&sta, 0, sizeof(sta));
    if (cs_p2p_lookup(current) || current[0] ||
        pilot_wifi_d_status(CS_CTRL_PATH, &sta))
        return -1;
    int freq = (sta.connected && sta.frequency_mhz >= 2412) ? sta.frequency_mhz : 5745;
    if (pilot_wifi_brcm_available()) {
        if (system("/usr/bin/wl -i wlan0 mchan_algo 1 >/dev/null 2>&1; /usr/bin/wl -i wlan0 mchan_bw 10 >/dev/null 2>&1") != 0) {}
    }
    if (pilot_wifi_d_add(CS_CTRL_PATH, freq)) {
        if (pilot_wifi_brcm_available()) {
            if (system("/usr/bin/wl -i wlan0 mchan_bw 50 >/dev/null 2>&1; /usr/bin/wl -i wlan0 mchan_algo 0 >/dev/null 2>&1") != 0) {}
        }
        return -2;
    }

    int ready = 0;
    for (int i = 0; i < 110 && !ready; ++i) {
        usleep(30000);
        if (!g->ifname[0] && (cs_p2p_lookup(g->ifname) || !g->ifname[0])) continue;
        snprintf(path, sizeof(path), "%s/%s", PILOT_WIFI_DEFAULT_CTRL_DIR, g->ifname);
        ready = pilot_wifi_wpa_request(path, "STATUS", reply, sizeof(reply)) &&
                strstr(reply, "\nmode=P2P GO\n") && strstr(reply, "wpa_state=COMPLETED");
    }
    if (!ready) { cs_p2p_stop(g); return -3; }
    if (!cs_p2p_bss_is_up(g->ifname)) { cs_p2p_stop(g); return -12; }
    if (pilot_wifi_brcm_available() && pilot_wifi_is_safe_token(g->ifname, 16)) {
        char wlcmd[160];
        snprintf(wlcmd, sizeof(wlcmd),
                 "/usr/bin/wl -i %s PM 0 >/dev/null 2>&1; /usr/bin/wl -i %s frameburst 1 >/dev/null 2>&1",
                 g->ifname, g->ifname);
        if (system(wlcmd) != 0) {}
    }
    if (!cs_p2p_get_field(reply, "ssid=", g->ssid, sizeof(g->ssid))) { cs_p2p_stop(g); return -4; }
    if (!pilot_wifi_wpa_request(CS_CTRL_PATH, "STATUS", reply, sizeof(reply)) ||
        !cs_p2p_get_field(reply, "p2p_device_address=", g->mac, sizeof(g->mac))) {
        cs_p2p_stop(g);
        return -5;
    }
    if (!cs_p2p_configure_ip(g->ifname)) { cs_p2p_stop(g); return -6; }
    g->dhcp_fd = cs_p2p_bind(g->ifname, SOCK_DGRAM, 67);
    if (g->dhcp_fd < 0) { cs_p2p_stop(g); return -7; }
    g->listen_fd = cs_p2p_bind(g->ifname, SOCK_STREAM, 0);
    if (g->listen_fd < 0) { cs_p2p_stop(g); return -8; }

    struct sockaddr_in srv;
    socklen_t sz = sizeof(srv);
    if (getsockname(g->listen_fd, (struct sockaddr *)&srv, &sz)) { cs_p2p_stop(g); return -9; }
    g->port = ntohs(srv.sin_port);
    if (!pilot_wifi_wpa_request(path, "P2P_GET_PASSPHRASE", g->psk, sizeof(g->psk))) {
        cs_p2p_stop(g);
        return -10;
    }
    g->psk[strcspn(g->psk, "\n")] = '\0';
    if (strlen(g->psk) < 8) { cs_p2p_stop(g); return -11; }
    return 0;
}

#endif
