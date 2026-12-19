/* Observe the physical shutter contact via osal_rcv_msg_tmo. */
#include "pilot_canvas_internal.h"
#include "canvas_target.h"

#define APP_INPUT_QUEUE        0x005503E0u
#define APP_INPUT_SHUTTER_HALF 0x01F1u
#define APP_INPUT_SHUTTER_FULL 0x00A7u

typedef int (*ReceiveMessage)(unsigned int queue, void **message, long timeout);
typedef unsigned int (*MessageSize)(void *message);
typedef int (*FreeMessage)(unsigned int queue, void *message);

static ReceiveMessage g_receive;
static MessageSize    g_message_size;
static FreeMessage    g_free_msg;
static int            g_shutter_half;
static u64            g_last_s2_press_ms;
static PilotCanvasS2InterceptFn g_s2_cb;
static void                    *g_s2_user;

static int observe_input(unsigned int queue, void **message, long timeout)
{
    for (;;) {
        int result = g_receive(queue, message, timeout);
        if (result == 0 && queue == APP_INPUT_QUEUE && message && *message &&
            g_message_size(*message) == 32u) {
            u32 key[3];
            memcpy(key, *message, sizeof(key));
            if (key[0] == APP_INPUT_SHUTTER_HALF && key[2] <= 1u) {
                __atomic_store_n(&g_shutter_half, (int)key[2], __ATOMIC_RELEASE);
            } else if (key[0] == APP_INPUT_SHUTTER_FULL && key[2] <= 1u) {
                if (key[2] == 1u)
                    __atomic_store_n(&g_last_s2_press_ms, canvas_now_ms(), __ATOMIC_RELEASE);
                PilotCanvasS2InterceptFn cb = __atomic_load_n(&g_s2_cb, __ATOMIC_ACQUIRE);
                void *ud = __atomic_load_n(&g_s2_user, __ATOMIC_ACQUIRE);
                if (cb && cb((int)key[2], ud)) {
                    if (key[2] == 1u && __atomic_load_n(&g_shutter_half, __ATOMIC_ACQUIRE)) {
                        /* Convert intercepted S2-press into synthetic physical S1-release so appFw
                         * immediately unlocks AE/Tv for EVENT_REMOTE_SHUTTER_SPEED even if user
                         * keeps holding the physical shutter button down! */
                        u32 synth[3] = { APP_INPUT_SHUTTER_HALF, 0u, 0u };
                        memcpy(*message, synth, sizeof(synth));
                        __atomic_store_n(&g_shutter_half, 0, __ATOMIC_RELEASE);
                        return result;
                    }
                    if (g_free_msg)
                        (void)g_free_msg(queue, *message);
                    *message = NULL;
                    continue;
                }
            }
        }
        return result;
    }
}

__attribute__((visibility("default")))
PilotStatus pilot_canvas_set_s2_interceptor_v1(PilotCanvasS2InterceptFn cb, void *user)
{
    __atomic_store_n(&g_s2_user, user, __ATOMIC_RELEASE);
    __atomic_store_n(&g_s2_cb, cb, __ATOMIC_RELEASE);
    return PILOT_STATUS_OK;
}

int canvas_install_shutter_input(void)
{
    static const u32 expected_call[] = {
        0x12800002u, 0xAA1303E1u, 0x52807C00u, 0x72A00AA0u, 0x97F97BC4u,
    };
    const CanvasTarget *t = canvas_target_get();
    if (!(t->caps & CANVAS_CAP_SHUTTER) || !t->off ||
        !t->off->shutter_rcv_call || !t->off->shutter_rcv_got)
        return 0;
    uintptr_t base = canvas_appfw_base();
    if (!base || !g_api || !g_api->memory_read || !g_api->memory_patch)
        return 0;

    u32 call[sizeof(expected_call) / sizeof(expected_call[0])];
    if (g_api->memory_read(base + t->off->shutter_rcv_call, call, sizeof(call)) != PILOT_STATUS_OK ||
        memcmp(call, expected_call, sizeof(call)) != 0) {
        mlogf("CANVAS_FOCUS_INPUT unsupported receiver");
        return 0;
    }

    g_receive = (ReceiveMessage)dlsym(RTLD_DEFAULT, "osal_rcv_msg_tmo");
    g_message_size = (MessageSize)dlsym(RTLD_DEFAULT, "osal_msg_size");
    g_free_msg = (FreeMessage)dlsym(RTLD_DEFAULT, "osal_free_msg");
    if (!g_receive || !g_message_size) {
        mlogf("CANVAS_FOCUS_INPUT receiver symbols unavailable");
        return 0;
    }
    uintptr_t original = (uintptr_t)g_receive;
    uintptr_t replacement = (uintptr_t)observe_input;
    PilotStatus rc = g_api->memory_patch(base + t->off->shutter_rcv_got, &original,
                                         &replacement, sizeof(replacement));
    mlogf("CANVAS_FOCUS_INPUT install=%d queue=%x key=%x", rc,
          APP_INPUT_QUEUE, APP_INPUT_SHUTTER_HALF);
    return rc == PILOT_STATUS_OK;
}

int canvas_shutter_half_held(void)
{
    return __atomic_load_n(&g_shutter_half, __ATOMIC_ACQUIRE);
}

u64 canvas_shutter_last_s2_ms(void)
{
    return __atomic_load_n(&g_last_s2_press_ms, __ATOMIC_ACQUIRE);
}
