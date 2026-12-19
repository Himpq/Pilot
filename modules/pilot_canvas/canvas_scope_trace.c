#define _POSIX_C_SOURCE 200809L
#include "pilot_canvas_internal.h"
#include "canvas_scope_trace.h"

#include <time.h>

typedef struct {
    const char *stage;
    uint64_t start_us, wall_us, cpu_us;
    int detail;
} ScopeTraceEvent;

static pthread_mutex_t g_trace_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_trace_control_mu = PTHREAD_MUTEX_INITIALIZER;
static ScopeTraceEvent g_trace_events[8192];
static size_t g_trace_count, g_trace_dropped;
static uint64_t g_trace_start_us;
static int g_trace_active;

static uint64_t trace_clock_us(clockid_t clock)
{
    struct timespec ts;
    if (clock_gettime(clock, &ts) != 0)
        return 0;
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

uint64_t canvas_scope_trace_begin(void)
{
    if (!__atomic_load_n(&g_trace_active, __ATOMIC_ACQUIRE))
        return 0;
    return trace_clock_us(CLOCK_MONOTONIC);
}

uint64_t canvas_scope_trace_thread_us(void)
{
    return trace_clock_us(CLOCK_THREAD_CPUTIME_ID);
}

void canvas_scope_trace_end(const char *stage, uint64_t start_us, uint64_t cpu_start_us, int detail)
{
    if (!start_us || !__atomic_load_n(&g_trace_active, __ATOMIC_ACQUIRE))
        return;
    const uint64_t end_us = trace_clock_us(CLOCK_MONOTONIC);
    const uint64_t cpu_end = cpu_start_us ? canvas_scope_trace_thread_us() : 0;
    pthread_mutex_lock(&g_trace_mu);
    if (__atomic_load_n(&g_trace_active, __ATOMIC_RELAXED) && start_us >= g_trace_start_us) {
        if (g_trace_count < sizeof(g_trace_events) / sizeof(g_trace_events[0])) {
            g_trace_events[g_trace_count++] = (ScopeTraceEvent){
                stage, start_us, end_us - start_us, cpu_start_us ? cpu_end - cpu_start_us : 0, detail
            };
        } else {
            ++g_trace_dropped;
        }
    }
    pthread_mutex_unlock(&g_trace_mu);
}

__attribute__((visibility("default")))
void pilot_canvas_scope_trace_v1(int enable)
{
    pthread_mutex_lock(&g_trace_control_mu);
    pthread_mutex_lock(&g_trace_mu);
    const uint64_t now_us = trace_clock_us(CLOCK_MONOTONIC);
    if (enable) {
        g_trace_start_us = now_us;
        g_trace_count = g_trace_dropped = 0;
        __atomic_store_n(&g_trace_active, 1, __ATOMIC_RELEASE);
        pthread_mutex_unlock(&g_trace_mu);
    } else if (__atomic_load_n(&g_trace_active, __ATOMIC_RELAXED)) {
        __atomic_store_n(&g_trace_active, 0, __ATOMIC_RELEASE);
        pthread_mutex_unlock(&g_trace_mu);
        mlogf("SCOPE_TRACE begin_us=%llu end_us=%llu events=%zu dropped=%zu",
              (unsigned long long)g_trace_start_us, (unsigned long long)now_us,
              g_trace_count, g_trace_dropped);
        char batch[704] = {0};
        size_t used = 0;
        for (size_t i = 0; i < g_trace_count; ++i) {
            const ScopeTraceEvent *ev = &g_trace_events[i];
            char line[160];
            int len = snprintf(line, sizeof(line),
                               "SCOPE_STAGE stage=%s mono_us=%llu wall_us=%llu cpu_us=%llu detail=%d\n",
                               ev->stage, (unsigned long long)ev->start_us, (unsigned long long)ev->wall_us,
                               (unsigned long long)ev->cpu_us, ev->detail);
            if (len < 0 || (size_t)len >= sizeof(line))
                continue;
            if (used + (size_t)len >= sizeof(batch)) {
                mlog(batch);
                used = 0;
            }
            memcpy(batch + used, line, (size_t)len + 1u);
            used += (size_t)len;
        }
        if (used)
            mlog(batch);
    } else {
        pthread_mutex_unlock(&g_trace_mu);
    }
    pthread_mutex_unlock(&g_trace_control_mu);
}
