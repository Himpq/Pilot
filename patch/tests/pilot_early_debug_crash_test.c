#define _GNU_SOURCE
#include <fcntl.h>
#include <unistd.h>

__attribute__((visibility("default")))
void pilot_early_debug_main(void)
{
    int fd = open("/tmp/pilot_early_debug_ran.txt",
                  O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        static const char msg[] = "CRASH_TEST_ENTERED\n";
        ssize_t n = write(fd, msg, sizeof(msg) - 1);
        (void)n;
        (void)fsync(fd);
        close(fd);
    }

    /* Intentional controlled crash to verify fail-closed lock recovery. */
    volatile int *bad = (volatile int *)0;
    *bad = 0xdead;
}
