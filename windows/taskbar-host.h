#ifndef MEMORY_MONITOR_TASKBAR_HOST_H
#define MEMORY_MONITOR_TASKBAR_HOST_H

#include <windows.h>
#include <stdbool.h>

#define MM_TASKBAR_VALUE_CAP 24

typedef enum {
    MM_TASKBAR_FLOAT = 1,
    MM_TASKBAR_ABOUT,
    MM_TASKBAR_EXIT,
    /* The Explorer UI has accepted the latest feed caption. */
    MM_TASKBAR_READY
} mm_taskbar_command;

typedef struct {
    wchar_t used[MM_TASKBAR_VALUE_CAP];
    wchar_t total[MM_TASKBAR_VALUE_CAP];
    wchar_t percent[MM_TASKBAR_VALUE_CAP];
    bool valid;
    bool high;
} mm_taskbar_row;

typedef void (*mm_taskbar_command_fn)(mm_taskbar_command command, void *context);

void mm_taskbar_host_start(mm_taskbar_command_fn command, void *context,
                           const wchar_t *symbol_root);
bool mm_taskbar_host_update(const mm_taskbar_row rows[2]);
void mm_taskbar_host_hide(void);
void mm_taskbar_host_shutdown(void);

#endif
