#ifndef LEAKCHECK_H
#define LEAKCHECK_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// Print the current leak snapshot immediately.
void leakcheck_report(void);
// Drop all tracked state and start a fresh accounting window.
void leakcheck_reset(void);
// Return the number of allocations that are still alive.
size_t leakcheck_active_allocations(void);
// Return the number of bytes held by live allocations.
size_t leakcheck_active_bytes(void);
// Write a standalone HTML report with a timeline, module attribution, and leak graph.
int leakcheck_write_visual_report(const char *path);

#ifdef __cplusplus
}
#endif

#endif
