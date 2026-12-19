#ifndef PILOT_CANVAS_SCOPE_TRACE_H
#define PILOT_CANVAS_SCOPE_TRACE_H

#include <stdint.h>

uint64_t canvas_scope_trace_begin(void);
uint64_t canvas_scope_trace_thread_us(void);
void canvas_scope_trace_end(const char *stage, uint64_t start_us, uint64_t cpu_start_us, int detail);

#endif
