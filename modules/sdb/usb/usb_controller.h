/* SPDX-License-Identifier: MIT
 * A6700 2.00 cable detection and stock bus-power handoff. */
#ifndef PILOT_SDB_USB_CONTROLLER_H
#define PILOT_SDB_USB_CONTROLLER_H

/* On this body extcon can remain in device role after cable removal.
 * The physical port's VBUS edge counter also catches a rapid unplug/replug.
 * Use the IRQ name, not its assigned number. Zero means unavailable. */
static uint64_t usb_vbus_generation(void)
{
    FILE *f = fopen("/proc/interrupts", "r");
    if (!f) return 0;
    char row[512];
    uint64_t generation = 0;
    while (fgets(row, sizeof(row), f)) {
        row[strcspn(row, "\r\n")] = 0;
        char *name = strrchr(row, ' ');
        char *p = strchr(row, ':');
        if (!p || !name || strcmp(name + 1, "vbus0")) continue;
        ++p;
        for (;;) {
            char *end;
            unsigned long count = strtoul(p, &end, 10);
            if (end == p) break;
            if (!generation) generation = 1;
            generation += count;
            p = end;
        }
        break;
    }
    fclose(f);
    return generation;
}

/* On a cable-in boot the stock bus-power function can remain configured
 * across the first reconnect. Only hand over after an explicit SDB selection.
 * ILCE-6700 2.00 registers gadgetcore on demand. Its normal STOP releases the
 * UDC without unloading any stock driver (Sony usb/gcore/usb_gadgetcore.h). */
#define USB_IOC_GADGETCORE_STOP _IO(0xe2, 4)

static int usb_buspower_only(void)
{
    FILE *modules = fopen("/proc/modules", "r");
    if (!modules) return 0;
    int power = 0;
    char row[512];
    while (fgets(row, sizeof(row), modules)) {
        row[strcspn(row, " ")] = 0;
        if (!strcmp(row, "usbg_buspower")) power = 1;
        else if ((!strncmp(row, "usbg_", 5) && strcmp(row, "usbg_sen")) ||
                 !strncmp(row, "usb_f_", 6) || !strncmp(row, "g_", 2)) {
            power = 0;
            break;
        }
    }
    int ok = power && feof(modules) && !ferror(modules);
    fclose(modules);
    return ok;
}

/* gadgetcore is exclusively opened by the camera application. Use only
 * this process's existing device handles and leave their lifetime intact. */
static void usb_stop_buspower(const struct usb_session *session)
{
    if (!usb_buspower_only()) return;
    DIR *dir = opendir("/proc/self/fd");
    if (!dir) return;
    int core = -1, power = 0;
    struct dirent *entry;
    while ((entry = readdir(dir))) {
        if (entry->d_name[0] == '.') continue;
        char path[96];
        ssize_t n = readlinkat(dirfd(dir), entry->d_name, path, sizeof(path) - 1);
        if (n <= 0 || (size_t)n >= sizeof(path) - 1) continue;
        path[n] = 0;
        if (!strcmp(path, "/dev/usb/usbg_bspwr")) power = 1;
        if (!strcmp(path, "/dev/usb/gadgetcore")) {
            int fd = fcntl(atoi(entry->d_name), F_DUPFD_CLOEXEC, 0);
            if (fd < 0) break;
            char name[24];
            snprintf(name, sizeof(name), "%d", fd);
            ssize_t len = readlinkat(dirfd(dir), name, path, sizeof(path));
            if (len == (ssize_t)strlen("/dev/usb/gadgetcore") &&
                !memcmp(path, "/dev/usb/gadgetcore", (size_t)len)) {
                core = fd;
            } else {
                close(fd);
            }
        }
        if (core >= 0 && power) break;
    }
    closedir(dir);
    if (core < 0) return;
    if (power && usb_current() == USB_STARTING && !sdb_service_stopping() &&
        session->vbus && usb_vbus_generation() == session->vbus) {
        int rc = ioctl(core, USB_IOC_GADGETCORE_STOP, 0);
        sdb_logf("SDB_USB buspower stop=%d errno=%d", rc, rc ? errno : 0);
    }
    close(core);
}

#endif
