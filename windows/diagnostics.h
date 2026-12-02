#ifndef MEMORY_MONITOR_DIAGNOSTICS_H
#define MEMORY_MONITOR_DIAGNOSTICS_H
#include <windows.h>
#include <stdbool.h>

/* Owned by one producer. Identical failures are logged once, then recovery. */
typedef struct { const char *reason; DWORD error; } diagnostic_state;
bool diagnostics_start(const wchar_t *directory);
void diagnostics_stop(void);
void diagnose(diagnostic_state *state, const char *source, const char *reason,
              DWORD error, const char *details, ...);
#endif
