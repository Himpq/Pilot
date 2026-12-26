/*
 * Host test for the in-process SDB restart action: configuration is read
 * again, UI option values are synchronized, and no camera reboot is used.
 */
#define SDB_HOST_TEST
#include "../pilot_sdb.c"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static int pcreate_calls;
static int log_lines;
static const char *new_config =
    "ssid=newssid\npsk=newpass\ntoken=newtoken\ncountry=US\n"
    "allow_shell=1\nallow_exec=1\nallow_reboot=1\n"
    "fs_scope=all\nwifi_mode=2\n";

static PilotStatus mock_read(const PilotFileApi *file, const char *name,
                             void *data, size_t capacity, size_t *length)
{
    (void)file;
    if (strcmp(name, "wifi.conf") != 0)
        return PILOT_STATUS_NOT_FOUND;
    size_t n = strlen(new_config);
    if (n > capacity)
        return PILOT_STATUS_RANGE;
    memcpy(data, new_config, n);
    *length = n;
    return PILOT_STATUS_OK;
}

static PilotStatus mock_log(const char *line)
{
    (void)line;
    ++log_lines;
    return PILOT_STATUS_OK;
}

int __wrap_pthread_create(pthread_t *thread, const pthread_attr_t *attr,
                          void *(*entry)(void *), void *arg)
{
    (void)thread;
    (void)attr;
    (void)entry;
    (void)arg;
    ++pcreate_calls;
    return EAGAIN;
}

void sdb_host_test_on_reboot(void)
{
    abort();
}

int main(void)
{
    PilotLogApi log = {.print = mock_log};
    PilotFileApi file = {
        .struct_size = sizeof(file), .read_bytes = mock_read
    };
    PilotApi api = {
        .abi_version = PILOT_ABI_VERSION, .struct_size = sizeof(api),
        .log = &log, .file = &file
    };

    g_api = &api;
    snprintf(g_ssid, sizeof(g_ssid), "%s", "oldssid");
    snprintf(g_psk, sizeof(g_psk), "%s", "oldpass");
    snprintf(g_token, sizeof(g_token), "%s", "oldtoken");
    g_conf_loaded = 1;
    g_conf_ready = 1;
    sdb_register_ui_options();
    assert(g_sdb_options[0].value == 0);
    assert(g_sdb_options[3].value == 0);
    assert(g_sdb_options[4].kind == PILOT_UI_OPT_ACTION);
    assert(strcmp(g_sdb_options[4].label, "Restart SDB") == 0);

    sdb_restart_worker(NULL);
    assert(pcreate_calls == 3);
    assert(log_lines > 0);
    assert(g_conf_ready == 1);
    assert(strcmp(g_ssid, "newssid") == 0);
    assert(strcmp(g_psk, "newpass") == 0);
    assert(strcmp(g_token, "newtoken") == 0);
    assert(strcmp(g_country, "US") == 0);
    assert(g_allow_shell == 1 && g_allow_exec == 1 && g_allow_reboot == 1);
    assert(g_fs_all == 1 && g_wifi_mode == 2);
    assert(g_sdb_options[0].value == 1);
    assert(g_sdb_options[1].value == 1);
    assert(g_sdb_options[2].value == 1);
    assert(g_sdb_options[3].value == 2);
    assert(g_wifi_started == 0);
    printf("SDB in-process restart config reload: pass\n");
    return 0;
}
