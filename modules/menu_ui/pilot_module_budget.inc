/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: MIT
 * Pilot: https://github.com/Himpq/Pilot
 * Research: https://github.com/Himpq/FireHydrant (see Pilot NOTICE.md)
 */
/* Query lengths only. The loader stages every enabled file before initialization. */
static int module_budget_allows_enable(size_t candidate)
{
    typedef int (*open_fn)(const char *, void **, int);
    typedef int (*seek_fn)(void *, int64_t, int, int64_t *);
    typedef int (*close_fn)(void *);
    open_fn open_file = (open_fn)dlsym(RTLD_DEFAULT, "Fsys_Open");
    seek_fn seek_file = (seek_fn)dlsym(RTLD_DEFAULT, "Fsys_Seek");
    close_fn close_file = (close_fn)dlsym(RTLD_DEFAULT, "Fsys_Close");
    if (!open_file || !seek_file || !close_file) {
        ui_log("PILOT_UI_ERR module size API unavailable");
        return 0;
    }
    ensure_pilot_drive_letter();
    int64_t total = 0;
    for (size_t i = 0; i < g_mod_count; ++i) {
        if (!g_mod_enabled[i] && i != candidate)
            continue;
        char path[96];
        snprintf(path, sizeof(path), "%c:/pilot/%.64s", g_pilot_drive_letter, g_mod_names[i]);
        void *handle = NULL;
        int64_t size = -1;
        int rc = open_file(path, &handle, 1);
        if (rc == 0 && handle) {
            rc = seek_file(handle, 0, SEEK_END, &size);
            int closed = close_file(handle);
            if (rc == 0)
                rc = closed;
        }
        if (rc || size <= 0 || size > 2 * 1024 * 1024 || total + size > 8 * 1024 * 1024) {
            char msg[200];
            snprintf(msg, sizeof(msg), "PILOT_UI_ERR budget file=%s rc=%d size=%lld prior=%lld",
                     path, rc, (long long)size, (long long)total);
            ui_log(msg);
            return 0;
        }
        total += size;
    }
    return 1;
}
