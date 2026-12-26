#pragma once

#include <stdint.h>

/* Video Modes installs an absolute branch at the stock movie entry.
 * Never call the branch target. Ask its owner to verify it instead. */
typedef int (*ShutterTransitionOwner)(uint64_t target);

typedef struct {
    uint32_t load;
    uint32_t branch;
    uint64_t target;
} ShutterTransitionEntry;

static inline int shutter_transition_ready(const ShutterTransitionEntry *entry,
                                           ShutterTransitionOwner owner)
{
    if (entry->load == 0xA9B67BFDu)
        return 1;
    return entry->load == 0x58000050u && entry->branch == 0xD61F0200u &&
           owner && owner(entry->target);
}
