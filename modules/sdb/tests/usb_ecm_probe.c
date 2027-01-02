/* SPDX-License-Identifier: MIT
 * RUNSO smoke test for a live ILCE-6700. Keep the existing SDB listener and
 * bound the lifetime even if the host disconnects during enumeration. */
#define _GNU_SOURCE
#include "sdb_debug_mod.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

static char *report;
static size_t remaining;

static void sdb_logf(const char *format, ...)
{
    if (remaining < 2) return;
    va_list ap;
    va_start(ap, format);
    int n = vsnprintf(report, remaining, format, ap);
    va_end(ap);
    if (n < 0 || (size_t)n + 2 > remaining) {
        remaining = 0;
        return;
    }
    report[n] = '\n';
    report[n + 1] = 0;
    remaining -= n + 1;
    report += n + 1;
}

#include "../usb/sdb_usb.h"

__attribute__((visibility("default")))
int sdb_probe_main(const PilotApi *api, const char *arg, char *out, size_t cap)
{
    (void)api;
    if (!arg || strcmp(arg, "ecm-45s") || !out || !cap) return -EINVAL;
    report = out;
    remaining = cap;
    int sock = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (sock < 0) return -errno;
    struct usb_session session = {0};
    int rc = usb_prepare(sock, &session);
    if (rc < 0) {
        sdb_logf("prepare failed errno=%d owned=%zu", errno, session.count);
    } else {
        char last[64] = "";
        for (int i = 0; i < 90; ++i) {
            char state[64], speed[64];
            if (usb_read("/sys/class/udc/f10c0000.usb/state", state, sizeof(state)) < 0 ||
                usb_read("/sys/class/udc/f10c0000.usb/current_speed", speed, sizeof(speed)) < 0)
                break;
            if (strcmp(state, last)) {
                strcpy(last, state);
                state[strcspn(state, "\n")] = 0;
                speed[strcspn(speed, "\n")] = 0;
                sdb_logf("t=%dms state=%s speed=%s", i * 500, state, speed);
            }
            usleep(500000);
        }
    }
    close(sock);
    sdb_logf("releasing %zu modules", session.count);
    usb_release(&session);
    return rc;
}
