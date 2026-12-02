#ifndef MEMORY_MONITOR_TASKBAR_OVERLAY_H
#define MEMORY_MONITOR_TASKBAR_OVERLAY_H

#include <stdbool.h>

#define MM_TASKBAR_CLASS L"MemoryMonitorTaskbarWindow"
#define MM_TASKBAR_VALUE_CAP 24

typedef enum {
    MM_TASKBAR_FLOAT = 1,
    MM_TASKBAR_HELP,
    MM_TASKBAR_EXIT
} mm_taskbar_command;

typedef struct {
    wchar_t used[MM_TASKBAR_VALUE_CAP];
    wchar_t total[MM_TASKBAR_VALUE_CAP];
    wchar_t percent[MM_TASKBAR_VALUE_CAP];
    bool valid;
    bool high;
} mm_taskbar_row;

typedef void (*mm_taskbar_command_fn)(mm_taskbar_command command, void *context);

void mm_taskbar_overlay_start(mm_taskbar_command_fn command, void *context);
bool mm_taskbar_overlay_update(const mm_taskbar_row rows[2]);
void mm_taskbar_overlay_hide(void);
void mm_taskbar_overlay_shutdown(void);

#endif
