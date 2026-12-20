#include "../sigma_input_hook.c"
#include <assert.h>

static void *produce(void *arg)
{
    const struct timespec pause = {0, 5000000L};
    nanosleep(&pause, NULL);
    ring_push(arg);
    return NULL;
}

int main(void)
{
    SigmaInputEvent ev = {.words = {42}}, out;
    pthread_t thread;
    assert(!pthread_create(&thread, NULL, produce, &ev));
    uint64_t start = now_ms();
    sigma_input_wait(500);
    assert(sigma_input_pop(&out) && out.words[0] == 42);
    assert(now_ms() - start < 400);
    pthread_join(thread, NULL);
    ring_push(&ev);
    start = now_ms();
    sigma_input_wait(500);
    assert(now_ms() - start < 400);
    assert(sigma_input_pop(&out) && !sigma_input_pop(&out));
    puts("input wake and queued input OK");
}
