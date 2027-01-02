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

static int g_usb_link;

static int usb_link_up(void)
{
    return __atomic_load_n(&g_usb_link, __ATOMIC_ACQUIRE);
}

#include "usb_menu.h"

/* A failed sysfs read is not evidence of a rejected ECM interface. */
static int usb_carrier(void)
{
    char state[16];
    if (usb_read("/sys/class/net/" USB_SDB_NET "/carrier", state, sizeof(state))) return -1;
    if (state[0] == '1') return 1;
    return state[0] == '0' ? 0 : -1;
}

#define USB_ECM_GRACE_MS 6000
#define USB_BIND_TIMEOUT_MS 6000
#define USB_HANDOFF_DELAY_MS 1000
#define USB_REENUMERATE_MS 500

#include "usb_controller.h"

static int usb_has_line(const char *state, const char *line)
{
    size_t len = strlen(line);
    while (state) {
        if (!strncmp(state, line, len)) return 1;
        state = strchr(state, '\n');
        if (state) ++state;
    }
    return 0;
}

static void usb_begin_session(struct usb_session *session, uint64_t now, uint64_t vbus)
{
    *session = (struct usb_session){
        .phase = USB_BINDING,
        .protocol = USB_TRY_ECM,
        .vbus = vbus,
        .deadline = now + USB_BIND_TIMEOUT_MS,
        .handoff_after = now + USB_HANDOFF_DELAY_MS,
    };
    sdb_logf("SDB_USB selected");
}

static void usb_bind_gadget(struct usb_session *session, uint64_t now, const char *state)
{
    int error = usb_prepare(session);
    if (error == EBUSY && !session->count && now < session->deadline) {
        /* Allow normal asynchronous detach first. Recheck the owner on the
         * next poll before binding ECM, including after a successful STOP. */
        if (session->stock_gadget && session->handoff_after && now >= session->handoff_after &&
            usb_has_line(state, "USB_HOST=0\n")) {
            session->handoff_after = 0;
            usb_stop_buspower(session);
        }
        return;
    }
    session->deadline = 0;
    if (error) {
        usb_release(session);
        usb_publish(error == EBUSY ? USB_BUSY : USB_ERROR);
        sdb_logf("SDB_USB attach failed errno=%d", error);
        return;
    }
    session->phase = USB_BOUND;
    usb_publish(USB_WAIT_HOST);
    sdb_logf("SDB_USB attached " USB_SDB_IP " mode=%s vbus=%lu",
             session->protocol == USB_USE_NCM ? "NCM" : "ECM", (unsigned long)session->vbus);
}

static void usb_poll_link(struct usb_session *session, uint64_t now)
{
    /* Both CDC drivers raise carrier when the host enables the data
     * interface. A working link stays on its protocol until disconnect,
     * even when the host sleeps or has no IPv4 configuration yet. */
    int carrier = usb_carrier();
    if (carrier == 1) {
        if (session->protocol == USB_TRY_ECM) session->protocol = USB_KEEP_ECM;
        session->fallback_at = 0;
        usb_publish(USB_LINK_UP);
        return;
    }
    usb_publish(USB_WAIT_HOST);
    if (session->protocol != USB_TRY_ECM) return;
    char udc[32];
    if (carrier < 0 || usb_read(session->udc_state, udc, sizeof(udc)) ||
        (strcmp(udc, "addressed\n") && strcmp(udc, "configured\n"))) {
        /* Start the grace period only after the host sees the device. */
        session->fallback_at = 0;
        return;
    }
    if (!session->fallback_at) {
        session->fallback_at = now + USB_ECM_GRACE_MS;
        return;
    }
    if (now < session->fallback_at || usb_current() != USB_WAIT_HOST ||
        sdb_service_stopping() || usb_carrier() != 0)
        return;
    session->fallback_at = 0;
    if (usb_release(session)) {
        usb_publish(USB_ERROR);
        return;
    }
    /* Let the host see a disconnect. The next poll rechecks cable,
     * cancellation and UDC ownership before it binds the NCM gadget. */
    session->protocol = USB_USE_NCM;
    session->phase = USB_BINDING;
    session->next_check = now + USB_REENUMERATE_MS;
    session->deadline = now + USB_BIND_TIMEOUT_MS;
    session->handoff_after = 0;
    usb_publish(USB_STARTING);
    sdb_logf("SDB_USB ECM no carrier, trying NCM");
}

/* The listener serializes menu requests, cable events and driver changes.
 * Never start another dependency chain while the previous one is owned. */
static void usb_dialog_poll(struct usb_session *session)
{
    int requested = __atomic_exchange_n(&usb_requested, 0, __ATOMIC_ACQ_REL);
    if (requested < 0) {
        usb_release(session);
        sdb_logf("SDB_USB closed");
        return;
    }
    if (!requested && session->phase == USB_UNBOUND) return;
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts)) {
        usb_release(session);
        usb_publish(USB_ERROR);
        return;
    }
    uint64_t now = (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
    if (!requested && now < session->next_check) return;

    /* Back and select can arrive within one poll. A fresh selection always
     * starts on ECM, even if the previous NCM bind was still pending. */
    if (session->phase == USB_RELEASING || (requested && session->phase != USB_UNBOUND)) {
        if (usb_release(session)) {
            session->next_check = now + 500;
            if (requested) usb_publish(USB_BUSY);
            return;
        }
        if (!requested) return;
    }
    uint64_t vbus = usb_vbus_generation();
    if (requested) usb_begin_session(session, now, vbus);
    int changed = session->vbus && vbus && session->vbus != vbus;
    session->next_check = now + (session->phase == USB_BOUND ? 500 : 200);
    char state[256];
    if (changed || usb_read("/sys/class/extcon/extcon0/state", state, sizeof(state)) ||
        !usb_has_line(state, "USB=1\n")) {
        usb_publish(USB_NO_CABLE);
        usb_release(session);
        sdb_logf("SDB_USB detached vbus=%lu", (unsigned long)vbus);
        return;
    }
    if (session->phase == USB_BOUND)
        usb_poll_link(session, now);
    else
        usb_bind_gadget(session, now, state);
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
    usb_publish(USB_INACTIVE);
    usb_release(session);
}

#endif
