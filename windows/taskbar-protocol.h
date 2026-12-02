/* Shared by the viewer and its injected taskbar DLL. */
#pragma once
/* Each line starts with a severity marker so color and text are read atomically. */
#define TASKBAR_CLASS L"MemoryMonitor.TaskbarFeed.3"
#define TASKBAR_NORMAL L'='
#define TASKBAR_HIGH L'!'
#define TASKBAR_TICK L"MemoryMonitor.Tick.3"
#define TASKBAR_ACK (WM_APP + 31)
#define TASKBAR_COMMAND (WM_APP + 32)
#define TASKBAR_STATUS (WM_APP + 33)

/* Status values are stable across the injected DLL and the viewer. */
#define TASKBAR_STATUS_STARTED 1
#define TASKBAR_STATUS_SYMBOLS_READY 2
#define TASKBAR_STATUS_SYMBOLS_FAILED 3
#define TASKBAR_STATUS_PANEL_READY 4
#define TASKBAR_STATUS_TASKBAND_MISSING 5
#define TASKBAR_STATUS_XAML_FAILED 6
#define TASKBAR_STATUS_THREAD_FAILED 7

#define ID_EXIT 100
#define ID_ABOUT 101
#define ID_TASKBAR 106
