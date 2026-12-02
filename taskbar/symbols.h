// SPDX-License-Identifier: GPL-3.0
#ifndef MEMORY_MONITOR_TASKBAR_SYMBOLS_H
#define MEMORY_MONITOR_TASKBAR_SYMBOLS_H

#include <windows.h>

namespace memory_monitor {

using CTaskBandGetTaskbarHost = void*(WINAPI*)(void*, void*);
using TaskbarHostFrameHeight = int(WINAPI*)(void*);
using RefCountDecref = void(WINAPI*)(void*);

struct TaskbarSymbols {
    void* task_list_wnd_site_vftable{};
    size_t task_list_wnd_site_offset{};
    CTaskBandGetTaskbarHost get_taskbar_host{};
    TaskbarHostFrameHeight frame_height{};
    RefCountDecref decref{};
    DWORD error{};
    wchar_t detail[160]{};
};

// Resolves the private taskbar ABI. The primary path scans relocation-safe
// instruction signatures in the loaded module. A local Microsoft PDB cache is
// used only when that layout is not recognized.
bool ResolveTaskbarSymbols(HMODULE taskbar_module, void* task_band,
                           const wchar_t* symbol_root,
                           TaskbarSymbols* symbols) noexcept;

}  // namespace memory_monitor

#endif
