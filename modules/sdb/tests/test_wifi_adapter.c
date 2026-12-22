/*
 * Host-side checks for sdk/hardware/pilot_wifi.h.  These exercise the
 * camera-independent parts (policy checks, wpa_supplicant DGRAM request,
 * IPv4 query, TCP socket tuning and trampoline encodings).  Actual AArch64
 * execution of the generated stubs lives in test_wifi_trampoline_aarch64.c.
 */
#include "../hardware/pilot_wifi.h"

#include <assert.h>
#include <arpa/inet.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

static uint64_t decode_b(uint32_t word, uint64_t pc)
{
    assert((word & 0xfc000000u) == 0x14000000u);
    int64_t imm = (int64_t)(word & 0x03ffffffu);
    if (imm & 0x02000000)
        imm -= 0x04000000;
    return (uint64_t)((int64_t)pc + (imm << 2));
}

static uint64_t decode_movz64(const uint32_t *words)
{
    uint64_t value = 0;
    value |= (uint64_t)((words[0] >> 5) & 0xffffu);
    value |= (uint64_t)((words[1] >> 5) & 0xffffu) << 16;
    value |= (uint64_t)((words[2] >> 5) & 0xffffu) << 32;
    value |= (uint64_t)((words[3] >> 5) & 0xffffu) << 48;
    return value;
}

static void test_policy(void)
{
    assert(pilot_wifi_is_safe_token("wlan0", 16));
    assert(pilot_wifi_is_safe_token("CN", 4));
    assert(!pilot_wifi_is_safe_token("abcdef", 3));
    assert(!pilot_wifi_is_safe_token("", 4));
    assert(!pilot_wifi_is_safe_token("C N", 8));
    assert(!pilot_wifi_is_safe_token("CN\n", 8));

    assert(pilot_wifi_is_country_code("CN"));
    assert(pilot_wifi_is_country_code("00"));
    assert(!pilot_wifi_is_country_code("cn"));
    assert(!pilot_wifi_is_country_code("USA"));
    assert(!pilot_wifi_is_country_code("C1"));
    assert(!pilot_wifi_is_country_code(""));

    assert(pilot_wifi_is_safe_iface("wlan0"));
    assert(pilot_wifi_is_safe_iface("wlan-test.0"));
    assert(!pilot_wifi_is_safe_iface("wlan 0"));
    assert(!pilot_wifi_is_safe_iface("wlan0;id"));
    assert(!pilot_wifi_is_safe_iface(""));
}

static void test_trampoline_encoding(void)
{
    const uint64_t site = 0x003ea4ULL;
    const uint64_t tramp = 0x100000ULL;
    const uintptr_t callback = (uintptr_t)0x123456789abcULL;
    uint32_t code[32];
    size_t n = pilot_wifi_emit_res_trampoline(code, 32, site, tramp, callback);
    assert(n == 20u);
    assert(code[0] == 0xa9bb7bfdu); /* stp x29, x30, [sp, #-0x50]! */
    assert(code[16] == 0x7100201fu); /* cmp w0, #8 */
    assert(code[17] == 0x54000041u); /* b.ne +8 */
    assert(decode_b(code[18], tramp + 18u * 4u) == site + 0x08u);
    assert(decode_b(code[19], tramp + 19u * 4u) == site + 0x94u);
    assert(decode_movz64(&code[6]) == (uint64_t)callback);
    assert(code[10] == 0xd63f0200u); /* blr x16 */
    assert(code[15] == 0xa8c57bfdu); /* ldp x29, x30, [sp], #0x50 */

    n = pilot_wifi_emit_sus_trampoline(code, 32, 0x004320ULL, tramp, callback);
    assert(n == 20u);
    assert(code[16] == 0xa9bc7bfdu); /* original stp x29, x30, [sp, #-0x40]! */
    assert(code[17] == 0x910003fdu); /* original mov x29, sp */
    assert(code[18] == 0xa90153f3u); /* original stp x19, x20, [sp, #0x10] */
    assert(decode_b(code[19], tramp + 19u * 4u) == 0x004320ULL + 0x0cu);

    uint64_t target = 0;
    assert(pilot_wifi_bcond_target(0x3ea8ULL, 0x54000481u, &target));
    assert(target == 0x3f38ULL);
    assert(pilot_wifi_bcond_target(tramp + 17u * 4u, 0x54000041u, &target));
    assert(target == tramp + 19u * 4u);
    assert(!pilot_wifi_bcond_target(0x3ea8ULL, 0x14000000u, &target));
}

struct wpa_server {
    int fd;
    char path[108];
    char received[64];
    size_t received_len;
    int ok;
};

static void *wpa_server_main(void *arg)
{
    struct wpa_server *srv = (struct wpa_server *)arg;
    struct sockaddr_un peer;
    socklen_t peer_len = sizeof(peer);
    char request[64];
    ssize_t n = recvfrom(srv->fd, request, sizeof(request) - 1, 0,
                         (struct sockaddr *)&peer, &peer_len);
    if (n <= 0)
        return NULL;
    request[n] = '\0';
    memcpy(srv->received, request, (size_t)n + 1u);
    srv->received_len = (size_t)n;
    const char reply[] = "wpa_state=COMPLETED\nip_address=127.0.0.1\n";
    ssize_t sent = sendto(srv->fd, reply, strlen(reply), 0,
                          (struct sockaddr *)&peer, peer_len);
    srv->ok = sent == (ssize_t)strlen(reply);
    return NULL;
}

static void test_wpa_request(void)
{
    struct wpa_server srv;
    memset(&srv, 0, sizeof(srv));
    snprintf(srv.path, sizeof(srv.path), "/tmp/pilot-sdb-wpa-%ld.sock", (long)getpid());
    unlink(srv.path);
    srv.fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    assert(srv.fd >= 0);
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", srv.path);
    assert(bind(srv.fd, (struct sockaddr *)&addr, sizeof(addr)) == 0);

    pthread_t tid;
    assert(pthread_create(&tid, NULL, wpa_server_main, &srv) == 0);

    char reply[256];
    int ok = pilot_wifi_wpa_request(srv.path, "STATUS", reply, sizeof(reply));
    assert(pthread_join(tid, NULL) == 0);
    assert(ok == 1);
    assert(strcmp(srv.received, "STATUS") == 0);
    assert(strstr(reply, "wpa_state=COMPLETED") != NULL);
    assert(srv.ok);
    close(srv.fd);
    unlink(srv.path);

    char too_long[200];
    memset(too_long, 'a', sizeof(too_long) - 1u);
    too_long[sizeof(too_long) - 1u] = '\0';
    assert(pilot_wifi_wpa_request(too_long, "STATUS", reply, sizeof(reply)) == 0);
    assert(pilot_wifi_wpa_request("/tmp/pilot-sdb-does-not-exist.sock", "STATUS",
                                  reply, sizeof(reply)) == 0);
}

static void test_ipv4_and_tuning(void)
{
    char text[64];
    int ok = pilot_wifi_get_ipv4("lo", text, sizeof(text));
    assert(ok == 1);
    assert(strcmp(text, "127.0.0.1") == 0);
    assert(pilot_wifi_get_ipv4("p9no0", text, sizeof(text)) == 0);
    assert(strcmp(text, "p9no0 absent") == 0);

    int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    assert(fd >= 0);
    pilot_wifi_tune_tcp_socket(fd, 256 * 1024, 1);
    int nodelay = 0;
    socklen_t len = sizeof(nodelay);
    assert(getsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &nodelay, &len) == 0);
    assert(nodelay == 1);
    int rcvbuf = 0;
    len = sizeof(rcvbuf);
    assert(getsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rcvbuf, &len) == 0);
    assert(rcvbuf > 0);
    close(fd);
}

static void test_terminate_process_named(void)
{
    pid_t child = fork();
    assert(child >= 0);
    if (child == 0) {
        (void)prctl(PR_SET_NAME, "sdbwifi_test", 0, 0, 0);
        for (;;)
            pause();
    }
    usleep(50000);
    assert(pilot_wifi_signal_process_named("sdbwifi_test") == 1);
    int status = 0;
    assert(waitpid(child, &status, 0) == child);
    assert(WIFSIGNALED(status));
    assert(WTERMSIG(status) == SIGTERM || WTERMSIG(status) == SIGKILL);

    /* Nothing matching is also a successful no-op cleanup. */
    assert(pilot_wifi_signal_process_named("sdb-no-such-proc") == 1);
    assert(pilot_wifi_set_iface_up("p9no0", 0) == 0);
}

int main(void)
{
    test_policy();
    test_trampoline_encoding();
    test_wpa_request();
    test_ipv4_and_tuning();
    test_terminate_process_named();
    printf("SDB Wi-Fi adapter host checks: pass\n");
    return 0;
}
