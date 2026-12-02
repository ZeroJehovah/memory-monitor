#ifndef MEMORY_MONITOR_TASKBAR_INJECTOR_H
#define MEMORY_MONITOR_TASKBAR_INJECTOR_H

#include <windows.h>
#include <stdbool.h>
#include <stddef.h>

typedef struct {
    HANDLE process;
    DWORD process_id;
    HMODULE module_base;
    DWORD start_rva;
    DWORD stop_rva;
    bool started;
    bool start_pending;
} mm_taskbar_injector;

bool mm_taskbar_inject(mm_taskbar_injector *injector,
                       const wchar_t *dll_path,
                       const wchar_t *symbol_root,
                       DWORD *error, wchar_t *detail, size_t detail_count);
bool mm_taskbar_injector_healthy(const mm_taskbar_injector *injector);
void mm_taskbar_eject(mm_taskbar_injector *injector,
                      DWORD *error, wchar_t *detail, size_t detail_count);
void mm_taskbar_injector_close(mm_taskbar_injector *injector);

#endif
