#ifndef VMOD_OG_PLAYBACK_H
#define VMOD_OG_PLAYBACK_H

#include "pilot_mod_util.h"
#include <stddef.h>

/** Initialize permanent playback patches, CP DMM 0x369 resize, and GOT guard. */
void vmod_pb_init(const PilotApi *api);
void vmod_pb_trace_tick(const PilotApi *api);

/** Re-verify and self-heal av-cam.bin + CP DMM 0x369 after standby/wake. */
void vmod_pb_reapply(const PilotApi *api, const char *tag);

/** Apply or revert av-cam.bin OpenGate decoder + 50p/60p pool/underflow patches. */
int vmod_pb_apply_avcam(const PilotApi *api, int enable, char *err, size_t err_cap);

/** Resize CP DMM div#67 (mem_id 0x369) between 8x12.66MB (stock) and 7x14.50MB. */
int vmod_pb_apply_dmmyc(const PilotApi *api, int enable, char *err, size_t err_cap);

#endif
