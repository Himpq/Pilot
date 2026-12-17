# Pilot SDK configuration

Include `pilot_sdk.h` in a module. Bind once in `pilot_module_init`, before publishing callbacks or starting workers. This is a header-only module helper, not a change to `PilotApi`.

```c
#include "pilot_sdk.h"

struct Settings { int mode; int lcd; };
static PilotSdk sdk_storage;
static const PilotSdk *sdk;
static const PilotConfigInt fields[] = {
    PILOT_CONFIG_INT(struct Settings, mode, 0, 0, 5),
    PILOT_CONFIG_INT(struct Settings, lcd, 1, 0, 1),
};
static const PilotConfigSchema schema =
    PILOT_CONFIG_SCHEMA(struct Settings, fields, 128);

/* In pilot_module_init: sdk = pilot_sdk_bind(&sdk_storage, api); */
static PilotStatus load_settings(struct Settings *settings) {
    return sdk->config->load(sdk->config, "config.txt", settings, &schema);
}
```

Each field must be an `int`. The service reads once, fills defaults for
missing/invalid values, and returns the file status separately. It accepts
LF/CRLF and trailing spaces/tabs after an integer. `save` takes the same
schema, validates values, and writes one complete text payload using the
module's existing file API. Saving replaces the listed file's contents; it
does not preserve comments or unlisted keys and does not add atomic replacement.
The schema's text capacity includes the NUL terminator and may be up to 256
bytes. Config files use plain-text `key=value` lines, not JSON. Existing
modules do not have to opt in or rebuild.

Run the standalone host test from the repository root:

```sh
cc -std=c11 -Wall -Wextra -Werror -I sdk -I patch sdk/tests/test_config_compat.c -o /tmp/pilot-config-test
/tmp/pilot-config-test
```

# CP Memory Cave Allocator

Header-only cross-DSO CP code & state cave manager built directly on top of `PilotApi->cp_mem` (`read` + `patch`) without modifying `pilot.so`:

- Include `pilot_cpmem_alloc.h` and a generated camera target header (e.g. `cp_target_a6700_fw200.h`) generated from `sdk/cp_targets/*.json` via `python sdk/cp_targets/gen_cp_target.py`.
- Uses intra-DSO `pthread_mutex_t`, cross-DSO `flock("/tmp_wbshd/pilot/cp_alloc.lock")`, and CAS `patch(expected -> new)` headers (`[magic='CPAL', total_size, tag, state]`) to allocate non-overlapping CP code/state blocks across independent modules.
- When allocating in a `.rodata` code cave marked `requires_rodata_unlock`, it automatically clears the ARMv7 MMU L1 `XN` bit once at runtime on the CP side via the target's `uipc_scratch_va` + `trigger_site_va`.

Run the CP allocator tests from the repository root:

```sh
cc -std=c11 -Wall -Wextra -Werror -I sdk -I patch sdk/tests/test_cpmem_alloc.c -o /tmp/pilot-cpmem-test -pthread
/tmp/pilot-cpmem-test
python sdk/tests/test_rodata_unlock_unicorn.py
```

## Service-style `sdk->cpmem` & CP Heap L2 Alias

Bind a target config with `pilot_sdk_bind_cp(&sdk_storage, api, &kPilotCpTarget_a6700_fw200)` to use both static caves (`sdk->cpmem->cave`) and the CP heap L2 alias arena (`sdk->cpmem->malloc`):

- `sdk->cpmem->cave->alloc / alloc_state / free`: allocate from static code/state caves (same RW/exec VA, suitable for small stubs or 8-byte trampolines).
- `sdk->cpmem->malloc(cpmem, tag, size, &blk)`: on first use, bootstraps a 256 KiB CP `malloc` arena mapped as `RO/X` (`0x62E`) into `L1[0x37]` (`0x037xxxxx`) while keeping the original `0x036xxxxx` heap `XN=1`; subsequent calls carve blocks from the arena and return both `blk.rw_va` (`0x036xxxxx`) and `blk.exec_va` (`0x037xxxxx`).
- `sdk->cpmem->write_code(cpmem, &blk, offset, code, len)`: writes via `blk.rw_va` and flushes CP I-cache/BP (`ICIALLUIS`/`BPIALLIS`).
- `sdk->cpmem->hook_far(cpmem, hook_site_va, orig, with_link, blk.exec_va, tag)`: places an 8-byte `ldr.w pc, [pc, #0]` veneer in a static cave and patches `hook_site_va` to jump to `blk.exec_va`.

# AP Code Patch & Shared Trampoline Pool

Header-only AArch64 AP-side runtime patching and shared near-RX trampoline allocator (`pilot_ap_hook.h`), with zero `PilotApi` ABI changes:

- Process-wide singleton hub via `PILOT_AP_HOOK_HUB_V1` environment pointer so independent `RTLD_LOCAL` modules share one trampoline pool without extra daemon `.so` modules.
- `/proc/self/maps` parser & shared-library base lookup, plus a 3-pass near-RX allocator within +-128 MB branch range (`mmap` hint -> `MAP_FIXED_NOREPLACE` -> ELF `PROT_NONE` alignment gap).
- AArch64 `B`/`BL`/`ADRP` encode/decode, I/D-cache flush, atomic u32 code patch, and RO-data patch helpers.

Run the standalone host test from the repository root:

```sh
cc -std=c11 -Wall -Wextra -Werror -I sdk -I patch sdk/tests/test_ap_hook.c -o /tmp/pilot-ap-hook-test -pthread
/tmp/pilot-ap-hook-test
```

# Power Management (WBI Suspend/Resume) Lifecycle Hub

Header-only WBI soft power-off / wake coordinator (`pilot_pm_hook.h`) built on top of `pilot_ap_hook.h` and `pilot_target_select.h`, with zero `PilotApi` ABI changes:

- **Layer 1 (Lifecycle Event Bus)**: Acquires a single process-wide hub via `pilot_pm_hub_acquire(api)` (`PILOT_PM_HUB_V1`) and hooks `appFw.so`'s `model_suspend` / `model_resume` callsites once. Synchronous `on_suspend` callbacks run pre-suspend (<1 ms, zero CP/UIPC I/O) to park AP windows, while ONE serialized worker thread waits for AP `engine_manager` + CP UIPC readiness + post-wake settle before invoking `on_resume` handlers in priority order with race-free `pilot_pm_is_interrupted()` epoch checks.
- **Layer 2 (Declarative Static CP Patch Auto-Reinjection)**: Modules with fixed CP byte/LUT spans can call `hub->register_cp_patch_set(hub, &spec)` (or direct `pilot_pm_cp_patch_apply` / `pilot_pm_cp_patch_revert`). On resume, spans are verified in 256 B chunks and only re-injected when CP cold-restarted to stock.

Run the PM hub host test from the repository root:

```sh
cc -std=c11 -Wall -Wextra -Werror -I sdk -I patch sdk/tests/test_pm_hook.c -o /tmp/pilot-pm-hook-test -pthread
/tmp/pilot-pm-hook-test
```
