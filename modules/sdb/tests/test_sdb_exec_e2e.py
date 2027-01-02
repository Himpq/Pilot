#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
# SPDX-License-Identifier: MIT
# Pilot: https://github.com/Himpq/Pilot
"""Host end-to-end test for pilot_sdb MOD/RUNSO/REBOOT using tools/sdb.py."""

import os
import shutil
import subprocess
import sys
import tempfile
import textwrap
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
SDB_DIR = ROOT / "modules" / "sdb"
SDB_PY = ROOT / "tools" / "sdb.py"
WORK = Path("/tmp/sdb_e2e_test")
DBG_DIR = WORK / "debug"


def run_cli(port: int, *cli_args: str, check: bool = True, token: str = "sdb-host-test-token"):
    cmd = [sys.executable, str(SDB_PY), "127.0.0.1", "-p", str(port)]
    if token:
        cmd.extend(["-t", token])
    cmd.extend(cli_args)
    res = subprocess.run(cmd, capture_output=True, text=True, timeout=15)
    if check and res.returncode != 0:
        raise AssertionError(
            f"CLI failed ({res.returncode}): {' '.join(cli_args)}\n"
            f"stdout={res.stdout!r}\nstderr={res.stderr!r}"
        )
    return res


def compile_host_artifacts():
    if WORK.exists():
        shutil.rmtree(WORK)
    WORK.mkdir(parents=True)
    DBG_DIR.mkdir(parents=True)

    harness_c = WORK / "harness.c"
    harness_c.write_text(textwrap.dedent(r"""
        #define _GNU_SOURCE
        #include "pilot.h"
        #include <arpa/inet.h>
        #include <signal.h>
        #include <stdint.h>
        #include <stdio.h>
        #include <stdlib.h>
        #include <string.h>
        #include <unistd.h>

        extern int sdb_host_test_run_server(uint16_t port, const PilotApi *api,
                                            int allow_exec, int allow_reboot,
                                            volatile int *stop_flag);

        static volatile sig_atomic_t g_stop_sig = 0;
        static volatile int g_stop = 0;
        static int g_reboot_count = 0;
        static const char *g_log_path = NULL;
        static const char *g_reboot_path = NULL;

        static void on_sig(int sig) { (void)sig; g_stop = 1; g_stop_sig = 1; }

        static void append_event(const char *msg)
        {
            if (!g_log_path || !msg) return;
            FILE *fp = fopen(g_log_path, "a");
            if (!fp) return;
            fprintf(fp, "%s\n", msg);
            fclose(fp);
        }

        void sdb_host_test_on_reboot(void)
        {
            g_reboot_count++;
            append_event("REBOOT_CALLED");
            if (g_reboot_path) {
                FILE *fp = fopen(g_reboot_path, "w");
                if (fp) {
                    fprintf(fp, "%d\n", g_reboot_count);
                    fclose(fp);
                }
            }
            g_stop = 1;
        }

        /* Mock CP memory for miniraw_probe */
        static struct {
            uint64_t addr;
            uint8_t data[64];
            size_t len;
        } g_mock_cp[16];
        static size_t g_mock_count = 0;

        static void put_u32(uint8_t *p, uint32_t v)
        {
            p[0] = (uint8_t)(v & 0xffu);
            p[1] = (uint8_t)((v >> 8) & 0xffu);
            p[2] = (uint8_t)((v >> 16) & 0xffu);
            p[3] = (uint8_t)((v >> 24) & 0xffu);
        }

        static void put_u16(uint8_t *p, uint16_t v)
        {
            p[0] = (uint8_t)(v & 0xffu);
            p[1] = (uint8_t)((v >> 8) & 0xffu);
        }

        static void put_u64(uint8_t *p, uint64_t v)
        {
            put_u32(p, (uint32_t)(v & 0xffffffffu));
            put_u32(p + 4, (uint32_t)(v >> 32));
        }

        static void init_mock_cp(void)
        {
            /* FopdCtrl pointer */
            g_mock_cp[g_mock_count].addr = 0x019A1F40ULL;
            g_mock_cp[g_mock_count].len = 4;
            put_u32(g_mock_cp[g_mock_count].data, 0x01800000u);
            g_mock_count++;

            /* FopdCtrl body */
            g_mock_cp[g_mock_count].addr = 0x01800000ULL;
            g_mock_cp[g_mock_count].len = 0x30;
            put_u32(g_mock_cp[g_mock_count].data + 0x18, 0x01811111u); /* rcraw0 */
            put_u32(g_mock_cp[g_mock_count].data + 0x20, 0x01822222u);
            put_u32(g_mock_cp[g_mock_count].data + 0x24, 0x01833333u);
            put_u32(g_mock_cp[g_mock_count].data + 0x28, 0x01844444u);
            put_u32(g_mock_cp[g_mock_count].data + 0x2c, 0x01855555u);
            g_mock_count++;

            /* override byte */
            g_mock_cp[g_mock_count].addr = 0x0199EF3EULL;
            g_mock_cp[g_mock_count].len = 1;
            g_mock_cp[g_mock_count].data[0] = 0x02u;
            g_mock_count++;

            /* mask byte */
            g_mock_cp[g_mock_count].addr = 0x0199EF10ULL;
            g_mock_cp[g_mock_count].len = 1;
            g_mock_cp[g_mock_count].data[0] = 0x00u;
            g_mock_count++;

            /* desc2 */
            g_mock_cp[g_mock_count].addr = 0x015B4068ULL;
            g_mock_cp[g_mock_count].len = 64;
            put_u16(g_mock_cp[g_mock_count].data + 0x2c, 320);
            put_u16(g_mock_cp[g_mock_count].data + 0x2e, 240);
            g_mock_cp[g_mock_count].data[0x30] = 2;
            g_mock_cp[g_mock_count].data[0x31] = 2;
            put_u16(g_mock_cp[g_mock_count].data + 0x32, 4);
            put_u64(g_mock_cp[g_mock_count].data + 0x38, 0x0000000512340000ULL);
            g_mock_count++;

            /* ring */
            g_mock_cp[g_mock_count].addr = 0x0168BBA0ULL;
            g_mock_cp[g_mock_count].len = 48;
            put_u32(g_mock_cp[g_mock_count].data, 0x80020500u);
            g_mock_count++;

            /* ring_idx */
            g_mock_cp[g_mock_count].addr = 0x0199F47CULL;
            g_mock_cp[g_mock_count].len = 4;
            put_u32(g_mock_cp[g_mock_count].data, 1u);
            g_mock_count++;

            /* sync_opd */
            g_mock_cp[g_mock_count].addr = 0x015B4780ULL;
            g_mock_cp[g_mock_count].len = 32;
            put_u32(g_mock_cp[g_mock_count].data, 0xCAFEBABEu);
            g_mock_count++;
        }

        static PilotStatus mock_cp_read(uint64_t addr, void *out, size_t len)
        {
            for (size_t i = 0; i < g_mock_count; ++i) {
                if (g_mock_cp[i].addr == addr && len <= g_mock_cp[i].len) {
                    memcpy(out, g_mock_cp[i].data, len);
                    return PILOT_STATUS_OK;
                }
            }
            return PILOT_STATUS_NOT_FOUND;
        }

        static PilotStatus mock_log_print(const char *msg)
        {
            append_event(msg);
            return PILOT_STATUS_OK;
        }

        int main(int argc, char **argv)
        {
            if (argc < 6) return 2;
            uint16_t port = (uint16_t)atoi(argv[1]);
            int allow_exec = atoi(argv[2]);
            int allow_reboot = atoi(argv[3]);
            g_log_path = argv[4];
            g_reboot_path = argv[5];

            signal(SIGTERM, on_sig);
            signal(SIGINT, on_sig);
            init_mock_cp();

            static PilotLogApi log_api = { .print = mock_log_print };
            static PilotCpMemApi cp_api = {
                .struct_size = sizeof(PilotCpMemApi),
                .read = mock_cp_read,
            };
            static PilotApi api = {
                .abi_version = PILOT_ABI_VERSION,
                .struct_size = sizeof(PilotApi),
                .log = &log_api,
                .cp_mem = &cp_api,
                .version_string = "HostTest",
            };
            return sdb_host_test_run_server(port, &api, allow_exec, allow_reboot, &g_stop);
        }
    """))

    dummy_c = WORK / "dummy_mod.c"
    dummy_c.write_text(textwrap.dedent(r"""
        #include "sdb_debug_mod.h"
        #include <stdio.h>
        #include <string.h>

        static int g_counter = 0;

        __attribute__((visibility("default")))
        int sdb_mod_init(const PilotApi *api, const char *arg, char *out, size_t cap)
        {
            if (arg && strcmp(arg, "fail") == 0) {
                snprintf(out, cap, "intentional init failure\n");
                return -42;
            }
            g_counter = 0;
            if (api && api->log && api->log->print)
                api->log->print("DUMMY_INIT_V" DUMMY_VER);
            snprintf(out, cap, "init v%s arg=%s\n", DUMMY_VER, arg ? arg : "");
            return 0;
        }

        __attribute__((visibility("default")))
        int sdb_mod_call(const PilotApi *api, const char *arg, char *out, size_t cap)
        {
            (void)api;
            g_counter++;
            snprintf(out, cap, "call v%s count=%d arg=%s\n", DUMMY_VER, g_counter, arg ? arg : "");
            return 0;
        }

        __attribute__((visibility("default")))
        int sdb_mod_deinit(const PilotApi *api, char *out, size_t cap)
        {
            if (api && api->log && api->log->print)
                api->log->print("DUMMY_DEINIT_V" DUMMY_VER);
            snprintf(out, cap, "deinit v%s final=%d\n", DUMMY_VER, g_counter);
            return 0;
        }
    """))

    # Compile host SDB server binary
    subprocess.check_call([
        "gcc", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
        "-DSDB_HOST_TEST", f'-DSDB_DEBUG_DIR="{DBG_DIR}"',
        f"-I{ROOT / 'sdk'}", f"-I{ROOT / 'patch'}",
        f"-I{ROOT / 'modules' / 'menu_ui'}", f"-I{ROOT / 'tools' / 'runtime'}",
        f"-I{SDB_DIR}",
        str(SDB_DIR / "pilot_sdb.c"),
        str(ROOT / "tools" / "runtime" / "pilot_sha256.c"),
        str(harness_c),
        "-o", str(WORK / "sdb_host_srv"),
        "-lpthread", "-ldl", "-rdynamic",
    ])

    # Compile dummy v1, v2
    for ver in ("1", "2"):
        subprocess.check_call([
            "gcc", "-std=c11", "-O2", "-fPIC", "-shared", "-Wall", "-Wextra", "-Werror",
            f'-DDUMMY_VER="{ver}"',
            f"-I{ROOT / 'patch'}", f"-I{SDB_DIR}",
            str(dummy_c), "-o", str(WORK / f"dummy_v{ver}.so"),
        ])

    # Compile host dummy_probe.so (synthetic RUNSO probe, no device offsets)
    probe_c = WORK / "dummy_probe.c"
    probe_c.write_text(textwrap.dedent("""\
        #include "sdb_debug_mod.h"
        #include <stdio.h>
        #include <string.h>

        int sdb_probe_main(const PilotApi *api, const char *args, char *out, size_t out_cap)
        {
            uint32_t word = 0;
            if (!api || !api->cp_mem || !api->cp_mem->read) return -1;
            if (api->cp_mem->read(0x019a1f40ULL, &word, sizeof(word)) != PILOT_STATUS_OK)
                return -2;
            snprintf(out, out_cap, "dummy_probe arg=%s word=0x%08x\\n", args ? args : "", word);
            return 0;
        }
    """))
    subprocess.check_call([
        "gcc", "-std=c11", "-O2", "-fPIC", "-shared", "-Wall", "-Wextra", "-Werror",
        f"-I{ROOT / 'sdk'}", f"-I{ROOT / 'patch'}", f"-I{SDB_DIR}",
        str(probe_c),
        "-o", str(WORK / "dummy_probe_host.so"),
    ])


def start_server(port: int, allow_exec: int, allow_reboot: int, log_path: Path, reboot_path: Path):
    proc = subprocess.Popen([
        str(WORK / "sdb_host_srv"),
        str(port), str(allow_exec), str(allow_reboot),
        str(log_path), str(reboot_path),
    ])
    # Wait until accepting connections
    for _ in range(50):
        res = run_cli(port, "ping", check=False)
        if res.returncode == 0 and res.stdout.strip() == "OK":
            return proc
        time.sleep(0.05)
    proc.terminate()
    raise RuntimeError("Host SDB server failed to start")


def main():
    compile_host_artifacts()

    # 1. Permission-denied suite (allow_exec=0, allow_reboot=0)
    log1 = WORK / "events_denied.log"
    reb1 = WORK / "reboot_denied.txt"
    p1 = start_server(15555, 0, 0, log1, reb1)
    try:
        for cmd in [
            ("mod", "list"),
            ("mod", "load", "dummy", str(WORK / "dummy_v1.so")),
            ("runso", str(WORK / "dummy_probe_host.so")),
            ("reboot",),
        ]:
            res = run_cli(15555, *cmd, check=False)
            assert res.returncode != 0, f"expected failure for {cmd}, got OK: {res.stdout}"
            assert "disabled" in res.stderr, f"unexpected error for {cmd}: {res.stderr}"
    finally:
        p1.terminate()
        p1.wait(timeout=5)
    print("[PASS] 1. Permission gates block mod/runso/reboot when disabled")

    # 2. Full lifecycle + hot-reload + rollback + init-failure + runso + reboot
    log2 = WORK / "events_ok.log"
    reb2 = WORK / "reboot_ok.txt"
    p2 = start_server(15556, 1, 1, log2, reb2)
    try:
        # Load v1
        r = run_cli(15556, "mod", "load", "dummy", str(WORK / "dummy_v1.so"), "hello")
        assert "init v1 arg=hello" in r.stdout, r.stdout

        # List
        r = run_cli(15556, "mod", "list")
        assert "dummy gen=1 init=1 call=1 deinit=1" in r.stdout, r.stdout

        # Call twice
        r = run_cli(15556, "mod", "call", "dummy", "a1")
        assert "call v1 count=1 arg=a1" in r.stdout, r.stdout
        r = run_cli(15556, "mod", "call", "--timeout", "50", "dummy", "a2")
        assert "call v1 count=2 arg=a2" in r.stdout, r.stdout

        # Hot-reload v2 (must deinit v1 first)
        r = run_cli(15556, "mod", "load", "dummy", str(WORK / "dummy_v2.so"), "world")
        assert "[reloaded: deinit v1 final=2]" in r.stdout, r.stdout
        assert "init v2 arg=world" in r.stdout, r.stdout

        r = run_cli(15556, "mod", "call", "dummy", "b1")
        assert "call v2 count=1 arg=b1" in r.stdout, r.stdout

        # Unload v2
        r = run_cli(15556, "mod", "unload", "dummy")
        assert "deinit v2 final=1" in r.stdout, r.stdout

        # Verify both staged .so files remain in debug dir
        staged = sorted(p.name for p in DBG_DIR.glob("dummy_*.so"))
        assert staged == ["dummy_1.so", "dummy_2.so"], f"unexpected staged files: {staged}"
        print("[PASS] 2. MOD LOAD/LIST/CALL/hot-reload/UNLOAD and tmpfs retention")

        # Init failure rollback
        r = run_cli(15556, "mod", "load", "badmod", str(WORK / "dummy_v1.so"), "fail", check=False)
        assert r.returncode != 0 and "rc=-42" in r.stderr and "intentional init failure" in r.stderr, r.stderr
        r = run_cli(15556, "mod", "list")
        assert "badmod" not in r.stdout, r.stdout
        print("[PASS] 3. Init failure triggers automatic deinit/dlclose rollback")

        # One-shot RUNSO with synthetic dummy_probe_host.so
        r = run_cli(15556, "runso", str(WORK / "dummy_probe_host.so"), "check1")
        assert "dummy_probe arg=check1 word=0x01800000" in r.stdout, r.stdout
        print("[PASS] 4. RUNSO dummy_probe read mock CP memory accurately")

        # Load v1 again, then issue REBOOT -> must deinit v1 before calling reboot
        r = run_cli(15556, "mod", "load", "dummy", str(WORK / "dummy_v1.so"), "prereboot")
        assert "init v1 arg=prereboot" in r.stdout, r.stdout
        r = run_cli(15556, "reboot")
        assert r.stdout.strip() == "OK rebooting", r.stdout
        p2.wait(timeout=5)
        assert reb2.read_text().strip() == "1", "reboot hook was not called exactly once"
        events = log2.read_text()
        assert events.rfind("DUMMY_DEINIT_V1") < events.rfind("REBOOT_CALLED"), events
        print("[PASS] 5. REBOOT unloads active debug modules first and invokes reboot(RB_AUTOBOOT)")
    finally:
        if p2.poll() is None:
            p2.terminate()
            p2.wait(timeout=5)

    print("ALL E2E TESTS PASSED")


if __name__ == "__main__":
    main()
