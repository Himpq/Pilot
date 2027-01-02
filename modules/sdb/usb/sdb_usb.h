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
static const struct usb_image usb_ncm[] = {
    USB_IMAGE(u_ether), USB_IMAGE(usb_f_ncm), USB_IMAGE(g_ncm)
};
#undef USB_IMAGE
_Static_assert(sizeof(usb_ecm) == sizeof(usb_ncm), "matching gadget dependency chains");

#define USB_DRIVER_COUNT (sizeof(usb_ecm) / sizeof(usb_ecm[0]))

struct usb_session {
    /* Only track modules loaded by this worker, in dependency order. */
    const char *owned[1 + USB_DRIVER_COUNT];
    size_t count;
    enum { USB_UNBOUND, USB_BINDING, USB_BOUND, USB_RELEASING } phase;
    enum { USB_TRY_ECM, USB_KEEP_ECM, USB_USE_NCM } protocol;
    uint64_t next_check, vbus;
    uint64_t deadline, handoff_after, fallback_at;
    int stock_gadget;
    char udc_state[320];
};

static int usb_release(struct usb_session *session)
{
    session->deadline = session->handoff_after = session->fallback_at = 0;
    while (session->count) {
        const char *name = session->owned[session->count - 1];
        if (syscall(SYS_delete_module, name, O_NONBLOCK) < 0 && errno != ENOENT) {
            /* Keep the busy module and its dependencies for the next poll. */
            if (session->phase != USB_RELEASING)
                sdb_logf("SDB_USB release %s errno=%d", name, errno);
            session->phase = USB_RELEASING;
            return -1;
        }
        --session->count;
    }
    session->phase = USB_UNBOUND;
    return 0;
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
static int usb_check_controller(struct usb_session *session)
{
    session->stock_gadget = 0;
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
        snprintf(session->udc_state, sizeof(session->udc_state),
                 "/sys/class/udc/%s/state", entry->d_name);
    }
    closedir(dir);
    if (count != 1) {
        errno = ENODEV;
        return -1;
    }
    char buf[1024];
    if (usb_read(path, buf, sizeof(buf))) return -1;
    int net_exists = access("/sys/class/net/" USB_SDB_NET, F_OK) == 0;
    if (!net_exists && errno != ENOENT) return -1;
    if (!strstr(buf, "USB_UDC_NAME=") || strstr(buf, "USB_UDC_DRIVER=") || net_exists) {
        session->stock_gadget = !net_exists &&
            strstr(buf, "USB_UDC_NAME=dwc3-gadget\n") &&
            strstr(buf, "USB_UDC_DRIVER=usb_gadgetcore\n");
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
    const struct usb_image *images = session->protocol == USB_USE_NCM ? usb_ncm : usb_ecm;
    for (size_t i = 0; i < USB_DRIVER_COUNT; ++i) {
        const struct usb_image *m = &images[i];
        const char *params = i + 1 == USB_DRIVER_COUNT ? USB_SDB_PARAMS : "";
        if (syscall(SYS_init_module, m->data, m->size, params) < 0) {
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
    return ioctl(fd, SIOCSIFFLAGS, &req);
}

/* Return an errno value so closing the ioctl socket cannot hide an error. */
static int usb_prepare(struct usb_session *session)
{
    if (usb_check_controller(session) < 0 || usb_load(session) < 0) return errno;
    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return errno;
    int error = usb_configure(fd) < 0 ? errno : 0;
    close(fd);
    return error;
}

#endif
