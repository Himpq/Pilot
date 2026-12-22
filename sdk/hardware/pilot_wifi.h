/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: MIT
 * Pilot: https://github.com/Himpq/Pilot
 */
#ifndef PILOT_SDK_HARDWARE_PILOT_WIFI_H
#define PILOT_SDK_HARDWARE_PILOT_WIFI_H

#include "pilot_ap_hook.h"

#include <arpa/inet.h>
#include <dlfcn.h>
#include <errno.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PILOT_WIFI_DEFAULT_IFACE     "wlan0"
#define PILOT_WIFI_DEFAULT_CTRL_DIR  "/tmp_network/run/wpa_supplicant"
#define PILOT_WIFI_DEFAULT_CTRL_PATH "/tmp_network/run/wpa_supplicant/wlan0"

/* Validate a simple ASCII token (interface name or 2-letter country code)
 * before passing to a shell command. */
static inline int pilot_wifi_is_safe_token(const char *s, size_t max_len)
{
    if (!s || !*s)
        return 0;
    size_t len = 0;
    for (const char *p = s; *p; ++p, ++len) {
        unsigned char c = (unsigned char)*p;
        if (len >= max_len)
            return 0;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '-'))
            return 0;
    }
    return 1;
}

/* Send one command over wpa_supplicant's UNIX DGRAM control socket.
 * Uses a fresh unbound-then-autobind local socket to isolate late replies.
 * Returns 1 on success with NUL-terminated reply, 0 on failure (sets errno). */
static inline int pilot_wifi_wpa_request(const char *ctrl_path,
                                         const char *command,
                                         char *reply,
                                         size_t capacity)
{
    if (!ctrl_path || !command || !reply || capacity < 2) {
        errno = EINVAL;
        return 0;
    }
    struct sockaddr_un local;
    struct sockaddr_un remote;
    memset(&local, 0, sizeof(local));
    memset(&remote, 0, sizeof(remote));
    local.sun_family = AF_UNIX;
    remote.sun_family = AF_UNIX;
    if (strlen(ctrl_path) >= sizeof(remote.sun_path)) {
        errno = ENAMETOOLONG;
        return 0;
    }
    snprintf(remote.sun_path, sizeof(remote.sun_path), "%s", ctrl_path);

    struct timeval timeout = { .tv_sec = 1, .tv_usec = 0 };
    int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return 0;

    ssize_t n = -1;
    size_t cmd_len = strlen(command);
    if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) == 0 &&
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) == 0 &&
        bind(fd, (struct sockaddr *)&local, offsetof(struct sockaddr_un, sun_path)) == 0 &&
        connect(fd, (struct sockaddr *)&remote, sizeof(remote)) == 0 &&
        send(fd, command, cmd_len, 0) == (ssize_t)cmd_len) {
        n = recv(fd, reply, capacity - 1, MSG_TRUNC);
    }
    int failure = n < 0 ? errno : (n == 0 ? EPROTO : EMSGSIZE);
    close(fd);
    if (n < 1 || (size_t)n >= capacity) {
        errno = failure;
        return 0;
    }
    reply[n] = '\0';
    return 1;
}

/* Convenience wrapper returning 1 iff wpa_supplicant replies "OK\n". */
static inline int pilot_wifi_wpa_ok(const char *ctrl_path, const char *command)
{
    char reply[32];
    return pilot_wifi_wpa_request(ctrl_path, command, reply, sizeof(reply)) &&
           strcmp(reply, "OK\n") == 0;
}

/* Query IPv4 address (or status string such as "wlan0 no IPv4" / "wlan0 down" /
 * "wlan0 absent") for the given interface. Returns 1 if a valid IPv4 was found. */
static inline int pilot_wifi_get_ipv4(const char *iface, char *text, size_t capacity)
{
    if (!iface || !text || capacity == 0)
        return 0;

    struct ifaddrs *interfaces = NULL;
    if (getifaddrs(&interfaces) != 0) {
        snprintf(text, capacity, "IPv4 query error %d", errno);
        return 0;
    }

    char fallback[64];
    snprintf(fallback, sizeof(fallback), "%s absent", iface);
    const char *state = fallback;
    char ip[INET_ADDRSTRLEN];
    int found = 0;

    for (struct ifaddrs *i = interfaces; i; i = i->ifa_next) {
        if (!i->ifa_name || strcmp(i->ifa_name, iface) != 0)
            continue;
        snprintf(fallback, sizeof(fallback), "%s %s",
                 iface, (i->ifa_flags & IFF_UP) ? "no IPv4" : "down");
        state = fallback;
        if (!(i->ifa_flags & IFF_UP) || !i->ifa_addr || i->ifa_addr->sa_family != AF_INET)
            continue;
        const struct sockaddr_in *addr = (const struct sockaddr_in *)i->ifa_addr;
        if (addr->sin_addr.s_addr && inet_ntop(AF_INET, &addr->sin_addr, ip, sizeof(ip))) {
            snprintf(text, capacity, "%s", ip);
            found = 1;
            break;
        }
    }
    if (!found)
        snprintf(text, capacity, "%s", state);
    freeifaddrs(interfaces);
    return found;
}

/* Open libWlanResource.so (already loaded or via dlopen). */
static inline void *pilot_wifi_open_wlan_resource(void)
{
    void *h = dlopen("libWlanResource.so", RTLD_NOLOAD | RTLD_NOW);
    if (!h)
        h = dlopen("libWlanResource.so", RTLD_NOW);
    return h;
}

/* Power up Sony WLAN hardware via libWlanResource.so (_Z9startWlanbhh).
 * Returns startWlan return code (0 on success), or -999 if unavailable. */
static inline int pilot_wifi_start_hw(void *wlan_handle)
{
    void *h = wlan_handle ? wlan_handle : pilot_wifi_open_wlan_resource();
    if (!h)
        return -999;

    int (*start_wlan)(int, int, int) =
        (int (*)(int, int, int))dlsym(h, "_Z9startWlanbhh");
    if (!start_wlan)
        return -999;
    return start_wlan(0, 0, 0);
}

/* Gracefully stop wpa_supplicant, dhcpcd, and bring down the WLAN interface
 * to prevent hardware lockups on hot suspend/power-off. */
static inline void pilot_wifi_stop_sta(const char *iface, const char *ctrl_path)
{
    if (ctrl_path && *ctrl_path) {
        char reply[128];
        (void)pilot_wifi_wpa_request(ctrl_path, "TERMINATE", reply, sizeof(reply));
    }
    if (pilot_wifi_is_safe_token(iface, 16)) {
        char cmd[128];
        snprintf(cmd, sizeof(cmd),
                 "killall -q wpa_supplicant dhcpcd >/dev/null 2>&1; "
                 "ip link set %s down >/dev/null 2>&1",
                 iface);
        if (system(cmd) != 0) {}
    }
}

/* Patch a single libWlanResource.so lifecycle entry point (AArch64) to invoke cb()
 * before executing the original prologue instructions. */
static inline int pilot_wifi_install_hook(void *wlan_handle,
                                          const char *sym_name,
                                          uint32_t exp0,
                                          uint32_t exp1,
                                          uint32_t exp2,
                                          uint64_t ne_target_off,
                                          void (*cb)(void))
{
    if (!wlan_handle || !sym_name || !cb)
        return 0;
    void *sym = dlsym(wlan_handle, sym_name);
    if (!sym)
        return 0;

    uint64_t site_va = (uint64_t)(uintptr_t)sym;
    uint32_t orig0 = 0u, orig1 = 0u, orig2 = 0u;
    memcpy(&orig0, (const void *)(uintptr_t)(site_va + 0u), 4u);
    memcpy(&orig1, (const void *)(uintptr_t)(site_va + 4u), 4u);
    memcpy(&orig2, (const void *)(uintptr_t)(site_va + 8u), 4u);
    if (orig0 != exp0 || orig1 != exp1 || orig2 != exp2)
        return 0;

    PilotApHookHub *hub = pilot_ap_hub_acquire();
    PilotApProcMaps maps;
    if (!hub || !pilot_ap_load_maps(&maps))
        return 0;

    uint64_t first = (site_va > 0x07000000ULL) ? (site_va - 0x07000000ULL) : 0x10000ULL;
    uint64_t last  = site_va + 0x07000000ULL;
    uint64_t tramp = 0u;
    if (!pilot_ap_pool_alloc(hub, &maps, first, last, 16u * 4u, 16u, NULL, NULL, &tramp, NULL))
        return 0;

    uint64_t fn = (uint64_t)(uintptr_t)cb;
    uint32_t code[16];
    size_t n = 0u;
    code[n++] = 0xa9bf7bfdu; /* stp x29, x30, [sp, #-16]! */
    code[n++] = 0x910003fdu; /* mov x29, sp */
    code[n++] = 0xa9bf07e0u; /* stp x0, x1, [sp, #-16]! */
    code[n++] = 0xd2800009u | (((uint32_t)((fn >>  0) & 0xffffu)) << 5);
    code[n++] = 0xf2a00009u | (((uint32_t)((fn >> 16) & 0xffffu)) << 5);
    code[n++] = 0xf2c00009u | (((uint32_t)((fn >> 32) & 0xffffu)) << 5);
    code[n++] = 0xf2e00009u | (((uint32_t)((fn >> 48) & 0xffffu)) << 5);
    code[n++] = 0xd63f0120u; /* blr x9 */
    code[n++] = 0xa8c107e0u; /* ldp x0, x1, [sp], #16 */
    code[n++] = 0xa8c17bfdu; /* ldp x29, x30, [sp], #16 */
    if (ne_target_off != 0u) {
        code[n++] = orig0;       /* cmp w0, #0x8 */
        code[n++] = 0x54000040u; /* b.eq +8 */
        if (!pilot_ap_encode_branch(tramp + n * 4u, site_va + ne_target_off, 0, &code[n]))
            return 0;
        ++n;
        code[n++] = orig2;       /* stp x29, x30, [sp, #-32]! */
    } else {
        code[n++] = orig0;
        code[n++] = orig1;
        code[n++] = orig2;
    }
    if (!pilot_ap_encode_branch(tramp + n * 4u, site_va + 12u, 0, &code[n]))
        return 0;
    ++n;

    if (!pilot_ap_pool_write(hub, tramp, code, n * 4u))
        return 0;
    uint32_t b_insn = 0u;
    if (!pilot_ap_encode_branch(site_va, tramp, 0, &b_insn))
        return 0;
    uint64_t p_start = site_va & ~(PILOT_AP_PAGE_SIZE - 1ULL);
    if (mprotect((void *)(uintptr_t)p_start, PILOT_AP_PAGE_SIZE,
                 PROT_READ | PROT_WRITE | PROT_EXEC) != 0)
        return 0;
    memcpy((void *)(uintptr_t)site_va, &b_insn, sizeof(b_insn));
    pilot_ap_flush_icache(site_va, sizeof(b_insn));
    (void)mprotect((void *)(uintptr_t)p_start, PILOT_AP_PAGE_SIZE, PROT_READ | PROT_EXEC);
    return 1;
}

/* Install A6700 FW 2.00 wlanResource_sus / wlanResource_res lifecycle hooks.
 * Pass non-NULL *sus_hooked / *res_hooked flags so each hook installs at most once. */
static inline void pilot_wifi_install_sus_res_hooks(void *wlan_handle,
                                                    int *sus_hooked,
                                                    int *res_hooked,
                                                    void (*on_suspend)(void),
                                                    void (*on_resume)(void))
{
    if (!wlan_handle)
        return;
    if (on_suspend && sus_hooked && !*sus_hooked) {
        *sus_hooked = pilot_wifi_install_hook(wlan_handle, "wlanResource_sus",
                                              0xa9bc7bfdu, 0x910003fdu, 0xa90153f3u,
                                              0u, on_suspend);
    }
    if (on_resume && res_hooked && !*res_hooked) {
        *res_hooked = pilot_wifi_install_hook(wlan_handle, "wlanResource_res",
                                              0x7100201fu, 0x54000481u, 0xa9be7bfdu,
                                              0x94u, on_resume);
    }
}

/* Set Wi-Fi regulatory domain (e.g. "CN", "US") via iw. Returns 0 on success. */
static inline int pilot_wifi_set_regdom(const char *country)
{
    if (!pilot_wifi_is_safe_token(country, 4))
        return -1;
    char cmd[64];
    snprintf(cmd, sizeof(cmd), "iw reg set %s >/dev/null 2>&1", country);
    return system(cmd) == 0 ? 0 : -1;
}

#define PILOT_WIFI_BRCM_WL_BIN       "/usr/bin/wl"

/* Return 1 if Broadcom's wl CLI is available on this target. */
static inline int pilot_wifi_brcm_available(void)
{
    return access(PILOT_WIFI_BRCM_WL_BIN, X_OK) == 0;
}

/* Read an integer iovar via /usr/bin/wl (avoids system()/ECHILD false failures).
 * Returns 0 on success with *out_val populated, -1 on failure. */
static inline int pilot_wifi_brcm_get_int(const char *iface, const char *iovar, int *out_val)
{
    if (!iface || !iovar || !out_val ||
        !pilot_wifi_is_safe_token(iface, 16) ||
        !pilot_wifi_is_safe_token(iovar, 32) ||
        !pilot_wifi_brcm_available())
        return -1;
    char cmd[128];
    snprintf(cmd, sizeof(cmd), "%s -i %s %s 2>/dev/null",
             PILOT_WIFI_BRCM_WL_BIN, iface, iovar);
    FILE *fp = popen(cmd, "r");
    if (!fp)
        return -1;
    char buf[64];
    size_t n = fread(buf, 1, sizeof(buf) - 1, fp);
    (void)pclose(fp); /* appFw SIGCHLD may make pclose return -1 (ECHILD). */
    if (n == 0)
        return -1;
    buf[n] = '\0';
    char *end = NULL;
    long v = strtol(buf, &end, 10);
    if (end == buf || (*end != '\0' && *end != '\n' && *end != '\r' && *end != ' '))
        return -1;
    *out_val = (int)v;
    return 0;
}

/* Set an integer iovar via /usr/bin/wl and verify via readback.
 * Returns 0 iff readback matches val. */
static inline int pilot_wifi_brcm_set_int(const char *iface, const char *iovar, int val)
{
    if (!iface || !iovar ||
        !pilot_wifi_is_safe_token(iface, 16) ||
        !pilot_wifi_is_safe_token(iovar, 32) ||
        !pilot_wifi_brcm_available())
        return -1;
    char cmd[128];
    snprintf(cmd, sizeof(cmd), "%s -i %s %s %d >/dev/null 2>&1",
             PILOT_WIFI_BRCM_WL_BIN, iface, iovar, val);
    if (system(cmd) != 0) {}
    int actual = 0;
    if (pilot_wifi_brcm_get_int(iface, iovar, &actual) != 0)
        return -1;
    return actual == val ? 0 : -1;
}

/* Enable or disable Wi-Fi power save.
 * On Broadcom bcmdhd (e.g. A6700 BCM4339), nl80211 `iw set power_save off`
 * returns 0 yet leaves firmware PM=2 active; prefer `wl -i <iface> PM <0|2>`
 * with readback verification when /usr/bin/wl is present. */
static inline int pilot_wifi_set_power_save(const char *iface, int enable)
{
    if (!pilot_wifi_is_safe_token(iface, 16))
        return -1;
    if (pilot_wifi_brcm_available())
        return pilot_wifi_brcm_set_int(iface, "PM", enable ? 2 : 0);
    char cmd[96];
    snprintf(cmd, sizeof(cmd), "iw dev %s set power_save %s >/dev/null 2>&1",
             iface, enable ? "on" : "off");
    return system(cmd) == 0 ? 0 : -1;
}

/* Apply TCP throughput tuning (send/recv buffer sizes and TCP_NODELAY) to fd. */
static inline void pilot_wifi_tune_tcp_socket(int fd, int buf_bytes, int nodelay)
{
    if (fd < 0)
        return;
    if (buf_bytes > 0) {
        (void)setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &buf_bytes, sizeof(buf_bytes));
        (void)setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &buf_bytes, sizeof(buf_bytes));
    }
    if (nodelay) {
        int one = 1;
        (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    }
}

/* Enable TCP keepalive on fd so dead/half-open peers are reclaimed promptly. */
static inline void pilot_wifi_set_tcp_keepalive(int fd, int idle_sec, int intvl_sec, int cnt)
{
    if (fd < 0)
        return;
    int one = 1;
    (void)setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one));
#ifdef TCP_KEEPIDLE
    if (idle_sec > 0)
        (void)setsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE, &idle_sec, sizeof(idle_sec));
#endif
#ifdef TCP_KEEPINTVL
    if (intvl_sec > 0)
        (void)setsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, &intvl_sec, sizeof(intvl_sec));
#endif
#ifdef TCP_KEEPCNT
    if (cnt > 0)
        (void)setsockopt(fd, IPPROTO_TCP, TCP_KEEPCNT, &cnt, sizeof(cnt));
#endif
}

#ifdef __cplusplus
}
#endif

#endif /* PILOT_SDK_HARDWARE_PILOT_WIFI_H */
