/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: MIT
 * Pilot: https://github.com/Himpq/Pilot
 */
/* Defensive startup tests: no sockets, worker threads, or device calls. */
#define SDB_HOST_TEST
#include "../pilot_sdb.c"

#include <assert.h>

static const char *config;
static size_t config_len;
static int reads;
static int worker_attempts;
static int disabled_logs;

static PilotStatus mock_read(const PilotFileApi *file, const char *name,
                             void *data, size_t capacity, size_t *length)
{
    (void)file;
    ++reads;
    assert(strcmp(name, "wifi.conf") == 0);
    if (!config) return PILOT_STATUS_NOT_FOUND;
    if (config_len > capacity) return PILOT_STATUS_RANGE;
    memcpy(data, config, config_len);
    *length = config_len;
    return PILOT_STATUS_OK;
}

static PilotStatus mock_log(const char *line)
{
    assert(strcmp(line, "SDB_DISABLED: wifi.conf needs valid ssid, psk and token") == 0);
    ++disabled_logs;
    return PILOT_STATUS_OK;
}

int __wrap_pthread_create(pthread_t *thread, const pthread_attr_t *attr,
                          void *(*entry)(void *), void *arg)
{
    (void)thread;
    (void)attr;
    (void)arg;
    assert(g_conf_ready && strcmp(g_token, "fixture-random-value") == 0);
    assert(entry == monitor || entry == sdb_server || entry == sdb_discover_server);
    ++worker_attempts;
    return EAGAIN; /* Count dispatches, but never create a real thread. */
}

int __wrap_socket(int domain, int type, int protocol)
{
    (void)domain;
    (void)type;
    (void)protocol;
    abort(); /* Even an attempted socket creation fails this test. */
}

void sdb_host_test_on_reboot(void)
{
    abort();
}

int main(int argc, char **argv)
{
    static char oversized[1100];
    static char long_token[200];
    assert(argc == 2);
    const char *scenario = argv[1];
    const int valid = strcmp(scenario, "valid") == 0;
    const int no_byte_reader = strcmp(scenario, "no-byte-reader") == 0;

    if (valid || no_byte_reader) config = "ssid=fixture\r\npsk=fixture\r\ntoken=fixture-random-value\r\n";
    else if (strcmp(scenario, "missing-file") == 0) config = NULL;
    else if (strcmp(scenario, "missing-token") == 0) config = "ssid=fixture\npsk=fixture\n";
    else if (strcmp(scenario, "empty-token") == 0) config = "ssid=fixture\npsk=fixture\ntoken=\n";
    else if (strcmp(scenario, "spaces") == 0) config = "ssid=fixture\npsk=fixture\ntoken=   \n";
    else if (strcmp(scenario, "control") == 0) config = "ssid=fixture\npsk=fixture\ntoken=fixture\tvalue\n";
    else if (strcmp(scenario, "duplicate") == 0) config = "ssid=fixture\npsk=fixture\ntoken=fixture\ntoken=another\n";
    else if (strcmp(scenario, "missing-psk") == 0) config = "token=fixture-random-value\n";
    else if (strcmp(scenario, "embedded-nul") == 0) {
        static const char bad[] = "ssid=fixture\npsk=fixture\ntoken=fixture\0\ntoken=ignored\n";
        config = bad;
        config_len = sizeof(bad) - 1;
    } else if (strcmp(scenario, "long-token") == 0) {
        const char *prefix = "ssid=fixture\npsk=fixture\ntoken=";
        size_t count = strlen(prefix);
        memcpy(long_token, prefix, count);
        memset(long_token + count, 'a', 128);
        config = long_token;
    } else if (strcmp(scenario, "oversized-file") == 0) {
        memset(oversized, 'a', sizeof(oversized) - 1);
        config = oversized;
    } else abort();
    if (config && !config_len) config_len = strlen(config);

    PilotLogApi log = { .print = mock_log };
    PilotFileApi file = { .struct_size = sizeof(file), .read_bytes = no_byte_reader ? NULL : mock_read };
    PilotApi api = { .abi_version = PILOT_ABI_VERSION, .struct_size = sizeof(api),
                     .log = &log, .file = &file };
    assert(pilot_module_init(&api) == ((valid || strcmp(scenario, "missing-psk") == 0) ? PILOT_STATUS_SYSTEM : PILOT_STATUS_OK));
    assert(reads == (no_byte_reader ? 0 : 1));
    if (valid || strcmp(scenario, "missing-psk") == 0) {
        assert(worker_attempts == 3 && disabled_logs == 0);
    } else {
        assert(worker_attempts == 0 && disabled_logs == 1);
        assert(!g_conf_ready && !g_token[0]);
        assert(!authenticate_client(-1));
        assert(monitor(NULL) == NULL && sdb_server(NULL) == NULL &&
               sdb_discover_server(NULL) == NULL);
    }
    printf("SDB startup gate: %s passed\n", scenario);
    return 0;
}
