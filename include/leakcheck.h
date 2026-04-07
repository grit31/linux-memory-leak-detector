#ifndef LEAKCHECK_H
#define LEAKCHECK_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

void leakcheck_report(void);
void leakcheck_reset(void);
size_t leakcheck_active_allocations(void);
size_t leakcheck_active_bytes(void);

#ifdef __cplusplus
}
#endif

#endif
