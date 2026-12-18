#define _POSIX_C_SOURCE 200809L
#include "../pilot_sample.c"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static char g_cfg_buf[128] = "enabled=1\nmode=2\n";
static char g_saved_cfg[128] = "";
static int g_log_calls = 0;
static int g_mlog_calls = 0;
static char g_last_log[128] = "";

static PilotStatus mock_read(const PilotFileApi *file,
                             const char *name,
                             char *buf,
                             size_t cap)
{
    (void)file;
    assert(strcmp(name, CONFIG_FILE_NAME) == 0);
    size_t len = strlen(g_cfg_buf);
    if (len >= cap)
        return PILOT_STATUS_RANGE;
    memcpy(buf, g_cfg_buf, len + 1u);
    return PILOT_STATUS_OK;
}

static PilotStatus mock_write(const PilotFileApi *file,
                              const char *name,
                              const char *text)
{
    (void)file;
    assert(strcmp(name, CONFIG_FILE_NAME) == 0);
    snprintf(g_saved_cfg, sizeof(g_saved_cfg), "%s", text);
    return PILOT_STATUS_OK;
}

static PilotStatus mock_log_print(const char *msg)
{
    ++g_log_calls;
    snprintf(g_last_log, sizeof(g_last_log), "%s", msg ? msg : "");
    return PILOT_STATUS_OK;
}

static PilotStatus mock_mlog_print(const PilotModuleLogApi *log, const char *msg)
{
    (void)log;
    ++g_mlog_calls;
    snprintf(g_last_log, sizeof(g_last_log), "%s", msg ? msg : "");
    return PILOT_STATUS_OK;
}

int main(void)
{
    PilotFileApi file = {
        .struct_size = sizeof(PilotFileApi),
        .read        = mock_read,
        .write       = mock_write,
    };
    PilotLogApi log_api = { .print = mock_log_print };
    PilotModuleLogApi mlog_api = { .print = mock_mlog_print };
    PilotApi api = {
        .abi_version    = PILOT_ABI_VERSION,
        .struct_size    = sizeof(PilotApi),
        .feature_flags  = PILOT_FEATURE_LOG | PILOT_FEATURE_MODULE_FILES,
        .file           = &file,
        .log            = &log_api,
        .mlog           = &mlog_api,
        .version_string = "Pilot test",
    };

    /* Verify incompatible API is rejected cleanly. */
    PilotApi bad = api;
    bad.abi_version = 1u;
    assert(pilot_module_init(&bad) == PILOT_STATUS_UNSUPPORTED);

    /* Verify metadata and model isolation export. */
    assert(strstr(pilot_module_meta, "@PILOT_META@id=sample;ver=0.1.0;caps=sdk=1@") != NULL);
    assert(strcmp(PILOT_MODULE_MODEL_FN(), PILOT_MODEL_ID) == 0);

    /* Initialize and verify loaded config + saved schema + logs. */
    assert(pilot_module_init(&api) == PILOT_STATUS_OK);
    assert(g_cfg.enabled == 1 && g_cfg.mode == 2);
    assert(strcmp(g_saved_cfg, "enabled=1\nmode=2\n") == 0);
    assert(g_log_calls >= 1 && g_mlog_calls >= 1);
    assert(strstr(g_last_log, "SAMPLE_INIT") != NULL);

    /* Simulate MenuUI callback toggling an option and saving config. */
    g_sample_options[0].value = 0;
    on_enabled_change(&g_sample_options[0], NULL);
    assert(g_cfg.enabled == 0);
    assert(strcmp(g_saved_cfg, "enabled=0\nmode=2\n") == 0);

    puts("sample module host tests passed");
    return 0;
}
