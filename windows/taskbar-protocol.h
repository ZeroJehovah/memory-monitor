/* Shared with the packaged Windhawk module. The feed caption holds two lines. */
#pragma once
/* Each line starts with a severity marker so color and text are read atomically. */
#define TASKBAR_CLASS L"MemoryMonitor.TaskbarFeed.3"
#define TASKBAR_NORMAL L'='
#define TASKBAR_HIGH L'!'
#define TASKBAR_TICK L"MemoryMonitor.Tick.3"
#define TASKBAR_ACK (WM_APP + 31)
#define TASKBAR_COMMAND (WM_APP + 32)
#define ID_EXIT 100
#define ID_ABOUT 101
#define ID_TASKBAR 106
