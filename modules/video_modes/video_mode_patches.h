#ifndef VIDEO_MODE_PATCHES_H
#define VIDEO_MODE_PATCHES_H

#include "pilot_mod_util.h"

typedef struct {
    uint32_t start_va;
    uint32_t end_va;
} VmodCpSpan;

void vmod_patch_begin(const PilotApi *api);
size_t vmod_patch_checkpoint(void);
int vmod_patch_rollback(size_t checkpoint);
int vmod_patch_flush_cp_dcache(const char *phase);
void vmod_patch_end(void);

int vmod_cp_lock_acquire(int *fd_out);
void vmod_cp_lock_release(int fd);
int vmod_cp_dcache_flush_range_locked(const PilotApi *api, uint32_t start_va, uint32_t end_va);
int vmod_cp_flush_icache_locked(const PilotApi *api);
int vmod_cp_dcache_flush_spans(const PilotApi *api, const VmodCpSpan *spans, size_t count);
int vmod_cp_dcache_flush_range(const PilotApi *api, uint32_t start_va, uint32_t end_va);

int vmod_patch_ap(uint64_t address, const uint8_t *after, size_t len, int protection);
int vmod_patch_avcam(int fd, uint64_t address, const uint8_t *after, size_t len);
int vmod_patch_avcam_mapped(uint8_t *dst, uint64_t address, const uint8_t *after, size_t len);
typedef struct {
    uint64_t address;
    const uint8_t *expected;
    const uint8_t *after;
    size_t len;
} VmodCpItem;

PilotStatus vmod_patch_cp(uint64_t address, const uint8_t *expected, const uint8_t *after,
                          size_t len, int code, uint32_t *applied, uint32_t *skipped);
PilotStatus vmod_patch_cp_batch(const VmodCpItem *items, size_t count, int code,
                                uint32_t max_gap, uint32_t *applied, uint32_t *skipped,
                                size_t *fail_index_out);

#endif
