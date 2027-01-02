/* SPDX-License-Identifier: MIT
 * ILCE-6700 2.00 only. Called by the single SDB listener thread. */
#ifndef PILOT_SDB_USB_H
#define PILOT_SDB_USB_H
#include <dirent.h>
#include <sys/syscall.h>
#include <sys/utsname.h>
#include "usb_images.h"

#define USB_SDB_IP "192.168.77.2"
#define USB_SDB_NET "usb0"
#define USB_SDB_MAC "02:67:00:55:55:02"
#define USB_SDB_PARAMS "host_addr=02:67:00:55:55:01 dev_addr=" USB_SDB_MAC " iProduct=Pilot-SDB"

struct usb_image {
    const char *name;
    const unsigned char *data;
    size_t size;
};

#define USB_IMAGE(name) {#name, image_##name, sizeof(image_##name)}
static const struct usb_image usb_ecm[] = {
    USB_IMAGE(u_ether), USB_IMAGE(usb_f_ecm), USB_IMAGE(g_ether)
};
#undef USB_IMAGE

/* Never unload a module already present when the worker started. */
struct usb_session {
    const char *owned[4];
    size_t count;
    uint64_t deadline, next_check, vbus;
};

static void usb_release(struct usb_session *session)
{
    while (session->count) {
        const char *name = session->owned[--session->count];
        if (syscall(SYS_delete_module, name, O_NONBLOCK) < 0)
            sdb_logf("SDB_USB release %s errno=%d", name, errno);
    }
}

static int usb_read(const char *path, char *buf, size_t size)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    ssize_t n = read(fd, buf, size - 1);
    int saved = errno;
    close(fd);
    if (n <= 0 || (size_t)n == size - 1) {
        errno = n < 0 ? saved : EIO;
        return -1;
    }
    buf[n] = 0;
    return 0;
}

/* Sony 4.9 reports the owner via uevent, even before enumeration. */
static int usb_check_controller(void)
{
    struct utsname uts;
    if (uname(&uts) < 0) return -1;
    if (strcmp(uts.release, "4.9.337-scel+") || strcmp(uts.machine, "aarch64")) {
        errno = ENOTSUP;
        return -1;
    }
    DIR *dir = opendir("/sys/class/udc");
    if (!dir) return -1;
    char path[320] = "";
    struct dirent *entry;
    int count = 0;
    while ((entry = readdir(dir))) {
        if (entry->d_name[0] == '.') continue;
        ++count;
        snprintf(path, sizeof(path), "/sys/class/udc/%s/uevent", entry->d_name);
    }
    closedir(dir);
    if (count != 1) {
        errno = ENODEV;
        return -1;
    }
    char buf[1024];
    if (usb_read(path, buf, sizeof(buf))) return -1;
    if (!strstr(buf, "USB_UDC_NAME=") || strstr(buf, "USB_UDC_DRIVER=") ||
        access("/sys/class/net/" USB_SDB_NET, F_OK) == 0) {
        errno = EBUSY;
        return -1;
    }
    return 0;
}

static int usb_load(struct usb_session *session)
{
    if (access("/sys/module/libcomposite", F_OK) < 0) {
        int fd = open("/usr/kmod/libcomposite.ko", O_RDONLY | O_CLOEXEC);
        if (fd < 0) return -1;
        int rc = syscall(SYS_finit_module, fd, "", 0);
        int saved = errno;
        close(fd);
        if (rc < 0) {
            errno = saved;
            return -1;
        }
        session->owned[session->count++] = "libcomposite";
    }
    for (size_t i = 0; i < sizeof(usb_ecm) / sizeof(usb_ecm[0]); ++i) {
        const struct usb_image *m = &usb_ecm[i];
        if (syscall(SYS_init_module, m->data, m->size, i == 2 ? USB_SDB_PARAMS : "") < 0) {
            int saved = errno;
            sdb_logf("SDB_USB load %s errno=%d", m->name, saved);
            errno = saved;
            return -1;
        }
        session->owned[session->count++] = m->name;
    }
    return 0;
}

static int usb_configure(int fd)
{
    char mac[32];
    if (usb_read("/sys/class/net/" USB_SDB_NET "/address", mac, sizeof(mac)))
        return -1;
    mac[strcspn(mac, "\n")] = 0;
    if (strcmp(mac, USB_SDB_MAC)) {
        errno = ENODEV;
        return -1;
    }
    struct ifreq req = {.ifr_name = USB_SDB_NET};
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_addr.s_addr = inet_addr(USB_SDB_IP)};
    memcpy(&req.ifr_addr, &addr, sizeof(addr));
    if (ioctl(fd, SIOCSIFADDR, &req) < 0) return -1;
    addr.sin_addr.s_addr = inet_addr("255.255.255.252");
    memcpy(&req.ifr_netmask, &addr, sizeof(addr));
    if (ioctl(fd, SIOCSIFNETMASK, &req) < 0 || ioctl(fd, SIOCGIFFLAGS, &req) < 0)
        return -1;
    req.ifr_flags |= IFF_UP;
    if (ioctl(fd, SIOCSIFFLAGS, &req) < 0) return -1;
    return setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, USB_SDB_NET, sizeof(USB_SDB_NET));
}

static int usb_prepare(int fd, struct usb_session *session)
{
    if (usb_check_controller() < 0) return -1;
    if (usb_load(session) < 0) return -1;
    return usb_configure(fd);
}

#endif
