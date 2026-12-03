#include "taskbar-host.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#include "diagnostics.h"
#include "resource.h"
#include "taskbar-injector.h"
#include "taskbar-protocol.h"

#define MM_TASKBAR_PATH_CAP 1024
#define MM_TASKBAR_CAPTION_CAP 320
#define MM_TASKBAR_ACK_MS 3500
#define MM_TASKBAR_RETRY_MS 2000

typedef struct {
    SRWLOCK lock;
    HWND feed;
    HANDLE wake, thread;
    mm_taskbar_command_fn command;
    void *command_context;
    bool requested, shutting_down, class_registered;
    uint64_t acknowledged_at;
    DWORD acknowledged_tick;
    DWORD last_status, last_status_error, published_tick;
    wchar_t dll_path[MM_TASKBAR_PATH_CAP];
    wchar_t symbol_root[MM_TASKBAR_PATH_CAP];
    diagnostic_state lifecycle_diag;
    diagnostic_state status_diag;
    diagnostic_state ack_diag;
} mm_taskbar_host_state;

static mm_taskbar_host_state host;

static bool join_path(wchar_t *out, size_t count, const wchar_t *directory,
                      const wchar_t *name) {
    return swprintf(out, count, L"%ls\\%ls", directory, name) > 0;
}

static bool module_paths(wchar_t *dll_path, wchar_t *symbol_path,
                         const wchar_t *symbol_root) {
    wchar_t executable[MM_TASKBAR_PATH_CAP];
    DWORD length = GetModuleFileNameW(NULL, executable,
                                      (DWORD)(sizeof(executable) / sizeof(executable[0])));
    if (!length || length >= sizeof(executable) / sizeof(executable[0])) return false;
    wchar_t *slash = wcsrchr(executable, L'\\');
    if (!slash) return false;
    *slash = 0;
    if (!join_path(dll_path, MM_TASKBAR_PATH_CAP, executable,
                   L"MemoryMonitorTaskbar.dll")) return false;
    if (GetFileAttributesW(dll_path) == INVALID_FILE_ATTRIBUTES) return false;
    if (symbol_root && *symbol_root) {
        wcsncpy_s(symbol_path, MM_TASKBAR_PATH_CAP, symbol_root, _TRUNCATE);
    } else {
        if (!join_path(symbol_path, MM_TASKBAR_PATH_CAP, executable, L"data\\symbols"))
            return false;
    }
    return true;
}

static void post_command(mm_taskbar_command command) {
    mm_taskbar_command_fn callback;
    void *context;
    AcquireSRWLockShared(&host.lock);
    callback = host.command;
    context = host.command_context;
    ReleaseSRWLockShared(&host.lock);
    if (callback) callback(command, context);
}

static LRESULT CALLBACK feed_proc(HWND window, UINT message, WPARAM wparam,
                                  LPARAM lparam) {
    if (window != host.feed) return DefWindowProcW(window, message, wparam, lparam);
    if (message == TASKBAR_ACK) {
        bool connected = false;
        AcquireSRWLockExclusive(&host.lock);
        DWORD tick = host.published_tick;
        if (tick && (DWORD)wparam == tick) {
            host.acknowledged_at = GetTickCount64();
            host.acknowledged_tick = tick;
            connected = true;
        }
        ReleaseSRWLockExclusive(&host.lock);
        if (connected) {
            diagnose(&host.ack_diag, "Taskbar host", NULL, 0,
                     "Explorer acknowledged tick=%lu", (unsigned long)wparam);
            /* The viewer's timer is intentionally coarse. Notify the same UI
               thread immediately so switching to taskbar mode does not leave
               the floating window visible for another sampling interval. */
            post_command(MM_TASKBAR_READY);
        }
        return 0;
    }
    if (message == TASKBAR_COMMAND) {
        bool connected;
        AcquireSRWLockShared(&host.lock);
        connected = host.acknowledged_at &&
                    GetTickCount64() - host.acknowledged_at <= MM_TASKBAR_ACK_MS;
        ReleaseSRWLockShared(&host.lock);
        if (connected && (wparam == ID_TASKBAR || wparam == ID_ABOUT || wparam == ID_EXIT)) {
            post_command(wparam == ID_TASKBAR ? MM_TASKBAR_FLOAT :
                         wparam == ID_ABOUT ? MM_TASKBAR_ABOUT : MM_TASKBAR_EXIT);
        }
        return 0;
    }
    if (message == TASKBAR_STATUS) {
        AcquireSRWLockExclusive(&host.lock);
        host.last_status = (DWORD)wparam;
        host.last_status_error = (DWORD)lparam;
        ReleaseSRWLockExclusive(&host.lock);
        const char *source = "Taskbar host status";
        switch (wparam) {
        case TASKBAR_STATUS_STARTED:
            diagnose(&host.status_diag, source, NULL, 0, "started");
            break;
        case TASKBAR_STATUS_SYMBOLS_READY:
            diagnose(&host.status_diag, source, NULL, 0, "taskbar symbols resolved");
            break;
        case TASKBAR_STATUS_PANEL_READY:
            diagnose(&host.status_diag, source, NULL, 0, "panel inserted into SystemTrayFrameGrid");
            break;
        case TASKBAR_STATUS_SYMBOLS_FAILED:
            diagnose(&host.status_diag, source, "taskbar private symbols failed",
                     (DWORD)lparam, "layout not recognized");
            break;
        case TASKBAR_STATUS_TASKBAND_MISSING:
            diagnose(&host.status_diag, source, "taskband window is unavailable",
                     (DWORD)lparam, "Explorer taskbar is not ready");
            break;
        case TASKBAR_STATUS_XAML_FAILED:
            diagnose(&host.status_diag, source, "taskbar XAML insertion failed",
                     (DWORD)lparam, "SystemTrayFrameGrid did not accept the panel");
            break;
        case TASKBAR_STATUS_THREAD_FAILED:
            diagnose(&host.status_diag, source, "taskbar UI-thread dispatch failed",
                     (DWORD)lparam, "WH_CALLWNDPROC hook or SendMessage failed");
            break;
        default:
            break;
        }
        return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

static bool register_feed_class(void) {
    if (host.class_registered) return true;
    WNDCLASSEXW cls = {.cbSize = sizeof(cls)};
    cls.lpfnWndProc = feed_proc;
    cls.hInstance = GetModuleHandleW(NULL);
    cls.lpszClassName = TASKBAR_CLASS;
    if (!RegisterClassExW(&cls)) {
        if (GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    }
    host.class_registered = true;
    return true;
}

static int field_width(const mm_taskbar_row rows[2], int field) {
    int width = 4;
    for (int row = 0; row < 2; ++row) {
        const wchar_t *value = field == 0 ? rows[row].used :
                               field == 1 ? rows[row].total : rows[row].percent;
        int length = (int)wcslen(value);
        if (length > width) width = length;
    }
    return width;
}

static bool publish_caption(const mm_taskbar_row rows[2]) {
    wchar_t lines[2][160];
    wchar_t caption[MM_TASKBAR_CAPTION_CAP];
    wchar_t previous[MM_TASKBAR_CAPTION_CAP];
    int used = field_width(rows, 0);
    int total = field_width(rows, 1);
    int percent = field_width(rows, 2);
    for (int row = 0; row < 2; ++row) {
        if (rows[row].valid) {
            swprintf(lines[row], sizeof(lines[row]) / sizeof(lines[row][0]),
                     L"%*ls/%*lsG %*ls%%", used, rows[row].used, total,
                     rows[row].total, percent, rows[row].percent);
        } else {
            swprintf(lines[row], sizeof(lines[row]) / sizeof(lines[row][0]),
                     L"%*ls/%*ls %*ls", used, L"-", total + 1, L"-",
                     percent + 1, L"-");
        }
    }
    swprintf(caption, sizeof(caption) / sizeof(caption[0]),
             L"%lc%ls\n%lc%ls",
             rows[0].high ? TASKBAR_HIGH : TASKBAR_NORMAL, lines[0],
             rows[1].high ? TASKBAR_HIGH : TASKBAR_NORMAL, lines[1]);
    if (!GetWindowTextW(host.feed, previous,
                        (int)(sizeof(previous) / sizeof(previous[0]))) ||
        wcscmp(previous, caption)) {
        if (!SetWindowTextW(host.feed, caption)) return false;
    }
    DWORD tick = (DWORD)(uint64_t)(GetTickCount64() | 1u);
    AcquireSRWLockExclusive(&host.lock);
    if (tick == host.published_tick) ++tick;
    host.published_tick = tick;
    ReleaseSRWLockExclusive(&host.lock);
    return SetPropW(host.feed, TASKBAR_TICK, (HANDLE)(UINT_PTR)tick) != FALSE;
}

static void stop_injection(mm_taskbar_injector *injector) {
    DWORD error = 0;
    wchar_t detail[240] = L"";
    mm_taskbar_eject(injector, &error, detail, sizeof(detail) / sizeof(detail[0]));
    if (error) {
        diagnose(&host.lifecycle_diag, "Taskbar injector",
                 "could not remove Explorer taskbar DLL", error, "%ls", detail);
    }
    mm_taskbar_injector_close(injector);
}

static DWORD WINAPI lifecycle_worker(void *unused) {
    (void)unused;
    mm_taskbar_injector injector = {0};
    uint64_t retry_at = 0;
    for (;;) {
        bool requested, shutting_down;
        wchar_t dll_path[MM_TASKBAR_PATH_CAP];
        wchar_t symbol_root[MM_TASKBAR_PATH_CAP];
        AcquireSRWLockShared(&host.lock);
        requested = host.requested;
        shutting_down = host.shutting_down;
        wcscpy(dll_path, host.dll_path);
        wcscpy(symbol_root, host.symbol_root);
        ReleaseSRWLockShared(&host.lock);
        if (shutting_down) break;
        if (!requested) {
            if (injector.process) stop_injection(&injector);
            retry_at = 0;
            WaitForSingleObject(host.wake, INFINITE);
            continue;
        }

        if (injector.process && !mm_taskbar_injector_healthy(&injector)) {
            stop_injection(&injector);
        }
        uint64_t now = GetTickCount64();
        if (!injector.process && now >= retry_at) {
            DWORD error = 0;
            wchar_t detail[240] = L"";
            diagnose(&host.lifecycle_diag, "Taskbar injector",
                     "loading taskbar DLL into Explorer", 0, "dll=%ls", dll_path);
            if (mm_taskbar_inject(&injector, dll_path, symbol_root, &error,
                                  detail, sizeof(detail) / sizeof(detail[0]))) {
                diagnose(&host.lifecycle_diag, "Taskbar injector", NULL, 0,
                         "DLL loaded in Explorer pid=%lu",
                         (unsigned long)injector.process_id);
            } else {
                diagnose(&host.lifecycle_diag, "Taskbar injector",
                         "could not inject Explorer", error, "%ls", detail);
                if (!injector.start_pending) mm_taskbar_injector_close(&injector);
                retry_at = now + MM_TASKBAR_RETRY_MS;
            }
        }
        WaitForSingleObject(host.wake, 1000);
    }
    if (injector.process) stop_injection(&injector);
    return 0;
}

void mm_taskbar_host_start(mm_taskbar_command_fn command, void *context,
                           const wchar_t *symbol_root) {
    wchar_t dll_path[MM_TASKBAR_PATH_CAP];
    wchar_t symbol_path[MM_TASKBAR_PATH_CAP];
    if (!module_paths(dll_path, symbol_path, symbol_root)) {
        diagnose(&host.lifecycle_diag, "Taskbar injector",
                 "taskbar DLL is missing", ERROR_FILE_NOT_FOUND,
                 "MemoryMonitorTaskbar.dll must be next to MemoryMonitor.exe");
        return;
    }
    if (!register_feed_class()) {
        diagnose(&host.lifecycle_diag, "Taskbar host",
                 "could not register feed window", GetLastError(), "%s", "");
        return;
    }
    HWND feed = host.feed;
    if (!feed) {
        feed = CreateWindowExW(WS_EX_TOOLWINDOW, TASKBAR_CLASS, L"", WS_POPUP,
                               0, 0, 0, 0, NULL, NULL,
                               GetModuleHandleW(NULL), NULL);
        if (!feed) {
            diagnose(&host.lifecycle_diag, "Taskbar host",
                     "could not create feed window", GetLastError(), "%s", "");
            return;
        }
        host.feed = feed;
    }
    AcquireSRWLockExclusive(&host.lock);
    host.command = command;
    host.command_context = context;
    wcscpy(host.dll_path, dll_path);
    wcscpy(host.symbol_root, symbol_path);
    host.requested = true;
    host.shutting_down = false;
    ReleaseSRWLockExclusive(&host.lock);
    if (!host.wake) {
        host.wake = CreateEventW(NULL, FALSE, FALSE, NULL);
        if (!host.wake) {
            diagnose(&host.lifecycle_diag, "Taskbar host",
                     "could not create worker event", GetLastError(), "%s", "");
            return;
        }
    }
    if (!host.thread) {
        host.thread = CreateThread(NULL, 0, lifecycle_worker, NULL, 0, NULL);
        if (!host.thread) {
            diagnose(&host.lifecycle_diag, "Taskbar host",
                     "could not create injection worker", GetLastError(), "%s", "");
            return;
        }
        diagnose(&host.lifecycle_diag, "Taskbar host",
                 "injection worker started", 0, "dll=%ls", dll_path);
    }
    SetEvent(host.wake);
}

bool mm_taskbar_host_update(const mm_taskbar_row rows[2]) {
    bool requested;
    AcquireSRWLockShared(&host.lock);
    requested = host.requested;
    ReleaseSRWLockShared(&host.lock);
    if (!requested || !host.feed || !rows || !publish_caption(rows)) return false;
    AcquireSRWLockShared(&host.lock);
    bool fresh = host.acknowledged_at &&
                 GetTickCount64() - host.acknowledged_at <= MM_TASKBAR_ACK_MS;
    ReleaseSRWLockShared(&host.lock);
    return fresh;
}

void mm_taskbar_host_hide(void) {
    AcquireSRWLockExclusive(&host.lock);
    host.requested = false;
    host.acknowledged_at = 0;
    host.acknowledged_tick = 0;
    ReleaseSRWLockExclusive(&host.lock);
    if (host.wake) SetEvent(host.wake);
}

void mm_taskbar_host_shutdown(void) {
    AcquireSRWLockExclusive(&host.lock);
    host.requested = false;
    host.shutting_down = true;
    ReleaseSRWLockExclusive(&host.lock);
    if (host.wake) SetEvent(host.wake);
    if (host.thread) {
        DWORD wait = WaitForSingleObject(host.thread, 20000);
        if (wait == WAIT_OBJECT_0) {
            CloseHandle(host.thread);
            host.thread = NULL;
        } else {
            diagnose(&host.lifecycle_diag, "Taskbar host",
                     "injection worker did not stop", ERROR_TIMEOUT,
                     "Explorer DLL may remain until the process exits");
        }
    }
    if (!host.thread) {
        if (host.wake) CloseHandle(host.wake);
        host.wake = NULL;
    }
    if (host.feed) {
        DestroyWindow(host.feed);
        host.feed = NULL;
    }
}
