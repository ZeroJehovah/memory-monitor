#include "taskbar-injector.h"

#include <tlhelp32.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#define MM_REMOTE_LOAD_TIMEOUT_MS 15000
#define MM_REMOTE_CALL_TIMEOUT_MS 8000
typedef NTSTATUS (NTAPI *nt_create_thread_ex_fn)(
    PHANDLE, ACCESS_MASK, PVOID, HANDLE, PVOID, PVOID, ULONG,
    SIZE_T, SIZE_T, SIZE_T, PVOID);
static void set_error(DWORD *error, wchar_t *detail, size_t count,
                      DWORD value, const wchar_t *format, ...) {
    va_list args;
    if (error) *error = value;
    if (detail && count) {
        va_start(args, format);
        _vsnwprintf_s(detail, count, _TRUNCATE, format, args);
        va_end(args);
    }
    if (!value) value = GetLastError();
    if (error) *error = value;
}

typedef struct {
    const BYTE *base;
    size_t size;
    const IMAGE_NT_HEADERS64 *nt;
} pe_file;

static bool file_range(const pe_file *pe, size_t offset, size_t size) {
    return pe && size <= pe->size && offset <= pe->size - size;
}

static const BYTE *rva_pointer(const pe_file *pe, DWORD rva, size_t size) {
    if (!pe || !pe->nt || rva < pe->nt->OptionalHeader.SizeOfHeaders) {
        return file_range(pe, rva, size) ? pe->base + rva : NULL;
    }
    const IMAGE_SECTION_HEADER *section = IMAGE_FIRST_SECTION(pe->nt);
    for (WORD i = 0; i < pe->nt->FileHeader.NumberOfSections; ++i, ++section) {
        size_t span = section->Misc.VirtualSize > section->SizeOfRawData
                          ? section->Misc.VirtualSize : section->SizeOfRawData;
        if (rva < section->VirtualAddress ||
            (size_t)rva + size > (size_t)section->VirtualAddress + span) continue;
        size_t offset = section->PointerToRawData + (rva - section->VirtualAddress);
        return file_range(pe, offset, size) ? pe->base + offset : NULL;
    }
    return NULL;
}

static bool export_rva(const pe_file *pe, const char *wanted, DWORD *rva) {
    if (!pe || !rva) return false;
    IMAGE_DATA_DIRECTORY dir =
        pe->nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    const IMAGE_EXPORT_DIRECTORY *exports =
        (const IMAGE_EXPORT_DIRECTORY *)rva_pointer(pe, dir.VirtualAddress, dir.Size);
    if (!exports || !exports->NumberOfNames) return false;
    const DWORD *names =
        (const DWORD *)rva_pointer(pe, exports->AddressOfNames,
                                   sizeof(DWORD) * exports->NumberOfNames);
    const WORD *ordinals =
        (const WORD *)rva_pointer(pe, exports->AddressOfNameOrdinals,
                                  sizeof(WORD) * exports->NumberOfNames);
    const DWORD *functions =
        (const DWORD *)rva_pointer(pe, exports->AddressOfFunctions,
                                   sizeof(DWORD) * exports->NumberOfFunctions);
    if (!names || !ordinals || !functions) return false;
    for (DWORD i = 0; i < exports->NumberOfNames; ++i) {
        const char *name = (const char *)rva_pointer(pe, names[i], 1);
        if (!name) continue;
        size_t offset = (const BYTE *)name - pe->base;
        size_t available = pe->size - offset;
        if (strnlen(name, available) == available || strcmp(name, wanted)) continue;
        WORD ordinal = ordinals[i];
        if (ordinal >= exports->NumberOfFunctions || !functions[ordinal]) return false;
        *rva = functions[ordinal];
        return true;
    }
    return false;
}

static bool read_exports(const wchar_t *dll_path, DWORD *start_rva, DWORD *stop_rva) {
    HANDLE file = CreateFileW(dll_path, GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER file_size = {0};
    HANDLE mapping = NULL;
    const BYTE *base = NULL;
    bool ok = false;
    if (GetFileSizeEx(file, &file_size) &&
        file_size.QuadPart >= (LONGLONG)sizeof(IMAGE_DOS_HEADER) &&
        file_size.QuadPart <= (LONGLONG)(64 * 1024 * 1024)) {
        mapping = CreateFileMappingW(file, NULL, PAGE_READONLY, 0, 0, NULL);
        base = mapping ? MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0) : NULL;
    }
    pe_file pe = {.base = base, .size = (size_t)file_size.QuadPart};
    if (base) {
        const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)base;
        if (dos->e_magic == IMAGE_DOS_SIGNATURE && dos->e_lfanew > 0 &&
            file_range(&pe, (size_t)dos->e_lfanew, sizeof(IMAGE_NT_HEADERS64))) {
            const IMAGE_NT_HEADERS64 *nt =
                (const IMAGE_NT_HEADERS64 *)(base + dos->e_lfanew);
            if (nt->Signature == IMAGE_NT_SIGNATURE &&
                nt->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
                pe.nt = nt;
                ok = export_rva(&pe, "MemoryMonitorTaskbarStart", start_rva) &&
                     export_rva(&pe, "MemoryMonitorTaskbarStop", stop_rva);
            }
        }
    }
    if (base) UnmapViewOfFile(base);
    if (mapping) CloseHandle(mapping);
    CloseHandle(file);
    return ok;
}

static bool find_taskbar_process(DWORD *process_id, HWND *taskbar) {
    HWND window = FindWindowW(L"Shell_TrayWnd", NULL);
    DWORD id = 0;
    if (!window || !GetWindowThreadProcessId(window, &id) || !id) return false;
    if (process_id) *process_id = id;
    if (taskbar) *taskbar = window;
    return true;
}

static bool is_explorer_process(HANDLE process) {
    wchar_t path[MAX_PATH * 4];
    DWORD count = (DWORD)(sizeof(path) / sizeof(path[0]));
    if (!QueryFullProcessImageNameW(process, 0, path, &count)) return false;
    const wchar_t *name = wcsrchr(path, L'\\');
    name = name ? name + 1 : path;
    return !_wcsicmp(name, L"explorer.exe");
}

static bool find_module(DWORD process_id, const wchar_t *module_name,
                        HMODULE *base, wchar_t *path, size_t path_count,
                        DWORD *detail_error) {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32,
                                               process_id);
    if (snapshot == INVALID_HANDLE_VALUE) {
        if (detail_error) *detail_error = GetLastError();
        return false;
    }
    MODULEENTRY32W entry = {.dwSize = sizeof(entry)};
    bool found = false;
    for (BOOL more = Module32FirstW(snapshot, &entry); more; more = Module32NextW(snapshot, &entry)) {
        if (_wcsicmp(entry.szModule, module_name)) continue;
        if (base) *base = (HMODULE)entry.modBaseAddr;
        if (path && path_count) wcsncpy_s(path, path_count, entry.szExePath, _TRUNCATE);
        found = true;
        break;
    }
    DWORD error = found ? ERROR_SUCCESS : ERROR_MOD_NOT_FOUND;
    CloseHandle(snapshot);
    if (detail_error) *detail_error = error;
    return found;
}

static bool remote_call(HANDLE process, void *function, void *argument,
                        DWORD timeout, DWORD *result, DWORD *error,
                        wchar_t *detail, size_t detail_count) {
    HANDLE thread = NULL;
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    nt_create_thread_ex_fn create_thread = ntdll
        ? (nt_create_thread_ex_fn)(void *)GetProcAddress(ntdll, "NtCreateThreadEx") : NULL;
    if (create_thread) {
        NTSTATUS status = create_thread(&thread, THREAD_ALL_ACCESS, NULL, process,
                                        function, argument, 0, 0, 0, 0, NULL);
        if (status < 0) {
            set_error(error, detail, detail_count, (DWORD)status,
                      L"NtCreateThreadEx failed (status=0x%08lx)", (unsigned long)status);
            return false;
        }
    } else {
        thread = CreateRemoteThread(process, NULL, 0,
                                    (LPTHREAD_START_ROUTINE)function, argument, 0, NULL);
        if (!thread) {
            DWORD value = GetLastError();
            set_error(error, detail, detail_count, value,
                      L"CreateRemoteThread failed (%lu)", value);
            return false;
        }
    }
    DWORD wait = WaitForSingleObject(thread, timeout);
    if (wait != WAIT_OBJECT_0) {
        DWORD value = wait == WAIT_TIMEOUT ? ERROR_TIMEOUT : GetLastError();
        CloseHandle(thread);
        set_error(error, detail, detail_count, value,
                  wait == WAIT_TIMEOUT ? L"remote call timed out" :
                                         L"waiting for remote call failed");
        return false;
    }
    DWORD code = 0;
    if (!GetExitCodeThread(thread, &code)) {
        DWORD value = GetLastError();
        CloseHandle(thread);
        set_error(error, detail, detail_count, value,
                  L"GetExitCodeThread failed (%lu)", value);
        return false;
    }
    CloseHandle(thread);
    if (result) *result = code;
    return true;
}

static bool remote_export_address(HANDLE process, DWORD process_id,
                                  HMODULE remote_module, DWORD rva,
                                  void **address, DWORD *error,
                                  wchar_t *detail, size_t detail_count) {
    (void)process;
    (void)process_id;
    if (!remote_module || !rva) {
        set_error(error, detail, detail_count, ERROR_INVALID_ADDRESS,
                  L"invalid remote export address");
        return false;
    }
    *address = (BYTE *)remote_module + rva;
    return true;
}

static bool remote_kernel32_process(void *function, DWORD process_id,
                                    HANDLE process, void **remote_function,
                                    DWORD *error, wchar_t *detail, size_t detail_count) {
    HMODULE local_kernel32 = GetModuleHandleW(L"kernel32.dll");
    HMODULE remote_kernel32 = NULL;
    DWORD module_error = 0;
    if (!local_kernel32 || !function ||
        !find_module(process_id, L"KERNEL32.DLL", &remote_kernel32, NULL, 0, &module_error)) {
        set_error(error, detail, detail_count, module_error ? module_error : ERROR_MOD_NOT_FOUND,
                  L"Explorer KERNEL32.DLL is unavailable");
        return false;
    }
    DWORD rva = (DWORD)((BYTE *)function - (BYTE *)local_kernel32);
    *remote_function = (BYTE *)remote_kernel32 + rva;
    (void)process;
    return true;
}

static bool inject_load_library(HANDLE process, DWORD process_id,
                                const wchar_t *dll_path, HMODULE *remote_module,
                                DWORD *error, wchar_t *detail, size_t detail_count) {
    size_t path_bytes = (wcslen(dll_path) + 1) * sizeof(wchar_t);
    void *remote_path = VirtualAllocEx(process, NULL, path_bytes, MEM_COMMIT | MEM_RESERVE,
                                       PAGE_READWRITE);
    if (!remote_path) {
        DWORD value = GetLastError();
        set_error(error, detail, detail_count, value,
                  L"VirtualAllocEx path failed (%lu)", value);
        return false;
    }
    void *load_library = NULL;
    void *remote_load_library = NULL;
    if (!WriteProcessMemory(process, remote_path, dll_path, path_bytes, NULL) ||
        !remote_kernel32_process((void *)&LoadLibraryW, process_id, process,
                                 &remote_load_library, error, detail, detail_count)) {
        if (error && *error == ERROR_SUCCESS) *error = GetLastError();
        VirtualFreeEx(process, remote_path, 0, MEM_RELEASE);
        return false;
    }
    load_library = remote_load_library;

    /* Same core sequence as Windhawk: allocate/write executable bootstrap,
       protect it read-execute, then create a remote thread in Explorer. */
    BYTE bootstrap[] = {
        0x48, 0xB8, 0,0,0,0,0,0,0,0, /* mov rax, LoadLibraryW */
        0x48, 0xB9, 0,0,0,0,0,0,0,0, /* mov rcx, remote path */
        0x48, 0x83, 0xEC, 0x28,       /* sub rsp, 0x28 */
        0xFF, 0xD0,                   /* call rax */
        0x48, 0x83, 0xC4, 0x28,       /* add rsp, 0x28 */
        0xC3                          /* ret */
    };
    memcpy(bootstrap + 2, &load_library, sizeof(load_library));
    memcpy(bootstrap + 12, &remote_path, sizeof(remote_path));
    void *remote_code = VirtualAllocEx(process, NULL, sizeof(bootstrap),
                                       MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote_code) {
        DWORD value = GetLastError();
        VirtualFreeEx(process, remote_path, 0, MEM_RELEASE);
        set_error(error, detail, detail_count, value,
                  L"VirtualAllocEx bootstrap failed (%lu)", value);
        return false;
    }
    DWORD old_protect = 0;
    bool written = WriteProcessMemory(process, remote_code, bootstrap, sizeof(bootstrap), NULL) &&
                   VirtualProtectEx(process, remote_code, sizeof(bootstrap), PAGE_EXECUTE_READ,
                                    &old_protect) &&
                   FlushInstructionCache(process, remote_code, sizeof(bootstrap));
    DWORD call_error = 0;
    DWORD ignored = 0;
    if (!written) {
        call_error = GetLastError();
        VirtualFreeEx(process, remote_code, 0, MEM_RELEASE);
        VirtualFreeEx(process, remote_path, 0, MEM_RELEASE);
        set_error(error, detail, detail_count, call_error,
                  L"could not prepare Explorer loader bootstrap");
        return false;
    }
    if (!remote_call(process, remote_code, NULL, MM_REMOTE_LOAD_TIMEOUT_MS,
                     &ignored, &call_error, detail, detail_count)) {
        /* The remote thread may still be running. Leaking this small mapping is
           safer than unmapping executable code or its path underneath it. */
        set_error(error, detail, detail_count, call_error,
                  L"Explorer loader bootstrap did not complete; remote mapping was retained");
        return false;
    }
    VirtualFreeEx(process, remote_code, 0, MEM_RELEASE);
    VirtualFreeEx(process, remote_path, 0, MEM_RELEASE);

    DWORD module_error = 0;
    if (!find_module(process_id, L"MemoryMonitorTaskbar.dll", remote_module,
                     NULL, 0, &module_error)) {
        set_error(error, detail, detail_count, module_error,
                  L"Explorer did not load MemoryMonitorTaskbar.dll");
        return false;
    }
    return true;
}

static bool remote_call_export(HANDLE process, HMODULE module, DWORD rva,
                               void *argument, DWORD timeout, DWORD *result,
                               DWORD *error, wchar_t *detail, size_t detail_count) {
    void *address = NULL;
    if (!remote_export_address(process, 0, module, rva, &address, error, detail, detail_count))
        return false;
    return remote_call(process, address, argument, timeout, result, error, detail, detail_count);
}

static bool remote_alloc_string(HANDLE process, const wchar_t *text, void **remote) {
    *remote = NULL;
    if (!text || !*text) return true;
    size_t bytes = (wcslen(text) + 1) * sizeof(wchar_t);
    *remote = VirtualAllocEx(process, NULL, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!*remote) return false;
    if (!WriteProcessMemory(process, *remote, text, bytes, NULL)) {
        VirtualFreeEx(process, *remote, 0, MEM_RELEASE);
        *remote = NULL;
        return false;
    }
    return true;
}

static bool start_loaded(mm_taskbar_injector *injector, const wchar_t *symbol_root,
                         bool *call_completed, DWORD *error, wchar_t *detail,
                         size_t detail_count) {
    if (call_completed) *call_completed = false;
    void *remote_symbols = NULL;
    if (!remote_alloc_string(injector->process, symbol_root, &remote_symbols)) {
        DWORD value = GetLastError();
        set_error(error, detail, detail_count, value,
                  L"could not pass the symbol path to Explorer (%lu)", value);
        return false;
    }
    DWORD result = 0;
    injector->start_pending = true;
    bool called = remote_call_export(injector->process, injector->module_base,
                                     injector->start_rva, remote_symbols,
                                     MM_REMOTE_CALL_TIMEOUT_MS, &result, error,
                                     detail, detail_count);
    if (remote_symbols) VirtualFreeEx(injector->process, remote_symbols, 0, MEM_RELEASE);
    if (!called) return false;
    injector->start_pending = false;
    if (call_completed) *call_completed = true;
    if (!result) {
        set_error(error, detail, detail_count, ERROR_DLL_INIT_FAILED,
                  L"MemoryMonitorTaskbarStart returned FALSE");
        return false;
    }
    injector->started = true;
    return true;
}

bool mm_taskbar_inject(mm_taskbar_injector *injector, const wchar_t *dll_path,
                       const wchar_t *symbol_root, DWORD *error,
                       wchar_t *detail, size_t detail_count) {
    if (error) *error = ERROR_SUCCESS;
    if (detail && detail_count) detail[0] = 0;
    if (!injector || !dll_path || !*dll_path) {
        set_error(error, detail, detail_count, ERROR_INVALID_PARAMETER,
                  L"taskbar DLL path is empty");
        return false;
    }
    if (!read_exports(dll_path, &injector->start_rva, &injector->stop_rva)) {
        set_error(error, detail, detail_count, ERROR_PROC_NOT_FOUND,
                  L"taskbar DLL exports are unavailable");
        return false;
    }
    if (!injector->process) {
        DWORD process_id = 0;
        if (!find_taskbar_process(&process_id, NULL)) {
            set_error(error, detail, detail_count, ERROR_NOT_FOUND,
                      L"Explorer taskbar is not available");
            return false;
        }
        HANDLE process = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
                                     PROCESS_VM_OPERATION | PROCESS_VM_READ |
                                     PROCESS_VM_WRITE | SYNCHRONIZE, FALSE, process_id);
        if (!process) {
            DWORD value = GetLastError();
            set_error(error, detail, detail_count, value,
                      L"OpenProcess Explorer failed (%lu)", value);
            return false;
        }
        if (!is_explorer_process(process)) {
            CloseHandle(process);
            set_error(error, detail, detail_count, ERROR_BAD_IMPERSONATION_LEVEL,
                      L"taskbar owner is not explorer.exe");
            return false;
        }
        injector->process = process;
        injector->process_id = process_id;
    }

    wchar_t remote_path[MAX_PATH * 4] = L"";
    DWORD module_error = 0;
    HMODULE remote_module = NULL;
    if (find_module(injector->process_id, L"MemoryMonitorTaskbar.dll",
                    &remote_module, remote_path,
                    sizeof(remote_path) / sizeof(remote_path[0]), &module_error)) {
        if (_wcsicmp(remote_path, dll_path)) {
            set_error(error, detail, detail_count, ERROR_ALREADY_EXISTS,
                      L"Explorer already has a different taskbar DLL loaded");
            return false;
        }
        injector->module_base = remote_module;
    } else if (module_error != ERROR_MOD_NOT_FOUND ||
               !inject_load_library(injector->process, injector->process_id,
                                    dll_path, &injector->module_base,
                                    error, detail, detail_count)) {
        if (module_error != ERROR_MOD_NOT_FOUND) {
            set_error(error, detail, detail_count, module_error,
                      L"could not enumerate Explorer modules (%lu)", module_error);
        }
        mm_taskbar_injector_close(injector);
        return false;
    }
    bool start_completed = false;
    if (!start_loaded(injector, symbol_root, &start_completed,
                      error, detail, detail_count)) {
        if (start_completed || !injector->start_pending) {
            mm_taskbar_eject(injector, NULL, NULL, 0);
            mm_taskbar_injector_close(injector);
        }
        return false;
    }
    return true;
}

bool mm_taskbar_injector_healthy(const mm_taskbar_injector *injector) {
    DWORD process_id = 0;
    return injector && injector->process && injector->module_base && injector->started &&
           find_taskbar_process(&process_id, NULL) &&
           process_id == injector->process_id &&
           WaitForSingleObject(injector->process, 0) == WAIT_TIMEOUT;
}

void mm_taskbar_eject(mm_taskbar_injector *injector, DWORD *error,
                      wchar_t *detail, size_t detail_count) {
    if (error) *error = ERROR_SUCCESS;
    if (!injector || !injector->process) return;
    if (injector->start_pending) {
        if (error) *error = ERROR_TIMEOUT;
        set_error(NULL, detail, detail_count, ERROR_TIMEOUT,
                  L"Start is still pending; Explorer DLL was not unloaded");
        return;
    }
    if (injector->started && !injector->stop_rva) {
        set_error(error, detail, detail_count, ERROR_PROC_NOT_FOUND,
                  L"taskbar DLL stop export is unavailable");
        return;
    }
    if (injector->module_base && injector->started) {
        DWORD result = 0;
        DWORD call_error = 0;
        if (!remote_call_export(injector->process, injector->module_base,
                                injector->stop_rva, NULL, MM_REMOTE_CALL_TIMEOUT_MS,
                                &result, &call_error, detail, detail_count)) {
            if (error) *error = call_error;
            return;
        }
        injector->started = false;
    }
    if (injector->module_base) {
        HMODULE local_kernel32 = GetModuleHandleW(L"kernel32.dll");
        void *remote_free = NULL;
        DWORD call_error = 0;
        DWORD result = 0;
        if (local_kernel32 && remote_kernel32_process((void *)&FreeLibrary,
                                                       injector->process_id,
                                                       injector->process,
                                                       &remote_free, &call_error,
                                                       detail, detail_count) &&
            remote_call(injector->process, remote_free, injector->module_base,
                        MM_REMOTE_CALL_TIMEOUT_MS, &result, &call_error,
                        detail, detail_count) && result) {
            injector->module_base = NULL;
        } else if (error && !*error) {
            *error = call_error ? call_error : ERROR_DLL_INIT_FAILED;
        }
    }
}

void mm_taskbar_injector_close(mm_taskbar_injector *injector) {
    if (!injector) return;
    if (injector->process) CloseHandle(injector->process);
    injector->process = NULL;
    injector->process_id = 0;
    injector->module_base = NULL;
    injector->start_rva = 0;
    injector->stop_rva = 0;
    injector->started = false;
    injector->start_pending = false;
}
