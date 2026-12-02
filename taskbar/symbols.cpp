// SPDX-License-Identifier: GPL-3.0
#include "symbols.h"

#include <dbghelp.h>

#include <algorithm>
#include <array>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <limits>
#include <string>

namespace memory_monitor {
namespace {

constexpr BYTE kWildcard = 0x100;

struct Section {
    BYTE* address{};
    size_t size{};
};

struct PatternByte {
    WORD value;
    constexpr PatternByte(WORD byte) : value(byte) {}
};

bool read_range(const void* address, size_t size) {
    if (!address || !size) {
        return false;
    }
    auto* current = static_cast<const BYTE*>(address);
    auto* end = current + size;
    while (current < end) {
        MEMORY_BASIC_INFORMATION info{};
        if (!VirtualQuery(current, &info, sizeof(info)) ||
            info.State != MEM_COMMIT ||
            (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)) ||
            !(info.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
                              PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE |
                              PAGE_EXECUTE_WRITECOPY))) {
            return false;
        }
        auto* region_end = static_cast<const BYTE*>(info.BaseAddress) +
                           info.RegionSize;
        current = std::min(end, region_end);
    }
    return true;
}

Section find_section(HMODULE module, const char* name) {
    auto* base = reinterpret_cast<BYTE*>(module);
    auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (!read_range(dos, sizeof(*dos)) || dos->e_magic != IMAGE_DOS_SIGNATURE) {
        return {};
    }
    auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    if (!read_range(nt, sizeof(*nt)) || nt->Signature != IMAGE_NT_SIGNATURE ||
        nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
        return {};
    }
    auto* section = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section) {
        char section_name[9]{};
        memcpy(section_name, section->Name, 8);
        if (!strcmp(section_name, name)) {
            return {base + section->VirtualAddress, section->Misc.VirtualSize};
        }
    }
    return {};
}

bool matches(const BYTE* candidate, const PatternByte* pattern, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        if (pattern[i].value != kWildcard && candidate[i] != pattern[i].value) {
            return false;
        }
    }
    return true;
}

template <size_t N>
uintptr_t scan(const Section& section, const PatternByte (&pattern)[N]) {
    if (!section.address || section.size < N) {
        return 0;
    }
    const auto* end = section.address + section.size - N + 1;
    for (const BYTE* current = section.address; current < end; ++current) {
        if (matches(current, pattern, N)) {
            return reinterpret_cast<uintptr_t>(current);
        }
    }
    return 0;
}

constexpr PatternByte kGetTaskbarHost[] = {
    0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B, 0x89, kWildcard,
    kWildcard, kWildcard, kWildcard, 0x48, 0x8B, 0xDA, 0x48, 0x8B, 0x01,
    0x48, 0x8B, 0x80, kWildcard, kWildcard, kWildcard, kWildcard, 0xE8,
    kWildcard, kWildcard, kWildcard, kWildcard, 0x48, 0x8B, 0xC3, 0x48,
    0x83, 0xC4, 0x20, 0x5B, 0xC3,
};

constexpr PatternByte kFrameHeight[] = {
    0x48, 0x83, 0xEC, 0x28, 0x48, 0x83, 0xC1, kWildcard, 0x48, 0x83,
    0x39, 0x00, 0x74, kWildcard, 0xE8, kWildcard, kWildcard, kWildcard,
    kWildcard, 0xF2, 0x0F, 0x2C, 0xC0, 0xEB, kWildcard, 0x33, 0xC0,
    0x48, 0x83, 0xC4, 0x28, 0xC3,
};

constexpr PatternByte kDecref[] = {
    0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B, 0xD9, 0x83,
    0xC8, 0xFF, 0xF0, 0x0F, 0xC1, 0x41, 0x08, 0x83, 0xF8, 0x01,
    0x75, kWildcard, 0x48, 0x8B, 0x01, 0x48, 0x8D, 0x0D, kWildcard,
    kWildcard, kWildcard, kWildcard, 0x48, 0x8B, 0x00, 0x48, 0x3B,
    0xC1, 0x75, kWildcard, 0x48, 0x8B, 0xCB, 0xE8, kWildcard, kWildcard,
    kWildcard, kWildcard, 0x83, 0xC8, 0xFF, 0xF0, 0x0F, 0xC1, 0x43,
    0x0C, 0x83, 0xF8, 0x01, 0x75, kWildcard, 0x48, 0x8B, 0x03, 0x48,
    0x8B, 0xCB, 0x48, 0x8B, 0x40, 0x08, 0xE8, kWildcard, kWildcard,
    kWildcard, kWildcard, 0x48, 0x83, 0xC4, 0x20,
};

constexpr PatternByte kCheckSize[] = {
    0x48, 0x83, 0xEC, 0x28, 0x48, 0x8B, 0x89, kWildcard, kWildcard,
    kWildcard, kWildcard, 0x48, 0x85, 0xC9, 0x74, kWildcard, 0x48,
    0x8B, 0x01,
};

constexpr PatternByte kGetStuckPlace[] = {
    0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B, 0x89, kWildcard,
    kWildcard, kWildcard, kWildcard, 0x48, 0x8B, 0xDA, 0x48, 0x8B,
    0x01, 0x48, 0x8B, 0x40, 0x40, 0xE8, kWildcard, kWildcard,
    kWildcard, kWildcard, 0x89, 0x03, 0x33, 0xC0, 0x48, 0x83, 0xC4,
    0x20, 0x5B, 0xC3,
};

bool inside(const Section& section, uintptr_t address, size_t size = 1) {
    auto begin = reinterpret_cast<uintptr_t>(section.address);
    return address >= begin && address - begin <= section.size &&
           size <= section.size - (address - begin);
}

void set_detail(TaskbarSymbols* symbols, const wchar_t* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    vswprintf(symbols->detail,
              sizeof(symbols->detail) / sizeof(symbols->detail[0]), fmt, args);
    va_end(args);
}

bool find_vftable(void* task_band, const Section& text,
                  const Section& rdata, uintptr_t check_size,
                  uintptr_t get_stuck_place, TaskbarSymbols* symbols) {
    auto* object = static_cast<BYTE*>(task_band);
    if (!read_range(object, 0x100)) {
        return false;
    }
    for (size_t offset = 0; offset < 0x100; offset += sizeof(void*)) {
        uintptr_t candidate{};
        memcpy(&candidate, object + offset, sizeof(candidate));
        if (!inside(rdata, candidate, sizeof(uintptr_t) * 6)) {
            continue;
        }
        auto* table = reinterpret_cast<const uintptr_t*>(candidate);
        if (table[3] == check_size && table[4] == get_stuck_place &&
            inside(text, table[0]) && inside(text, table[1]) &&
            inside(text, table[2]) && inside(text, table[5])) {
            symbols->task_list_wnd_site_vftable = reinterpret_cast<void*>(candidate);
            symbols->task_list_wnd_site_offset = offset;
            return true;
        }
    }
    return false;
}

struct SymbolEnumeration {
    TaskbarSymbols* symbols{};
    uintptr_t module_base{};
    std::array<uintptr_t, 64> vftables{};
    size_t vftable_count{};
    uintptr_t check_size{};
    uintptr_t get_stuck_place{};
};

BOOL CALLBACK enum_symbol(PSYMBOL_INFOW symbol, ULONG, PVOID context) {
    auto* enumeration = static_cast<SymbolEnumeration*>(context);
    if (!symbol || !symbol->Name[0]) {
        return TRUE;
    }
    const wchar_t* name = symbol->Name;
    auto& result = *enumeration->symbols;
    if (!result.get_taskbar_host &&
        (wcsstr(name, L"GetTaskbarHost@CTaskBand@@") ||
         !wcscmp(name, L"CTaskBand::GetTaskbarHost"))) {
        result.get_taskbar_host =
            reinterpret_cast<CTaskBandGetTaskbarHost>(symbol->Address);
    } else if (!result.frame_height &&
               (wcsstr(name, L"FrameHeight@TaskbarHost@@") ||
                !wcscmp(name, L"TaskbarHost::FrameHeight"))) {
        result.frame_height =
            reinterpret_cast<TaskbarHostFrameHeight>(symbol->Address);
    } else if (!result.decref &&
               (wcsstr(name, L"_Decref@_Ref_count_base@std@@") ||
                !wcscmp(name, L"std::_Ref_count_base::_Decref"))) {
        result.decref = reinterpret_cast<RefCountDecref>(symbol->Address);
    } else if (!enumeration->check_size &&
               (wcsstr(name, L"CheckSize@CTaskBand@@") ||
                !wcscmp(name, L"CTaskBand::CheckSize"))) {
        enumeration->check_size = symbol->Address;
    } else if (!enumeration->get_stuck_place &&
               (wcsstr(name, L"GetStuckPlace@CTaskBand@@") ||
                !wcscmp(name, L"CTaskBand::GetStuckPlace"))) {
        enumeration->get_stuck_place = symbol->Address;
    }
    if (enumeration->vftable_count < enumeration->vftables.size() &&
        wcsstr(name, L"CTaskBand::`vftable'")) {
        enumeration->vftables[enumeration->vftable_count++] = symbol->Address;
    }
    return TRUE;
}

bool resolve_with_pdb(HMODULE module, void* task_band,
                      const wchar_t* symbol_root, const Section& rdata,
                      TaskbarSymbols* symbols) {
    if (!symbol_root || !*symbol_root) {
        return false;
    }
    wchar_t module_path[MAX_PATH]{};
    if (!GetModuleFileNameW(module, module_path,
                            static_cast<DWORD>(std::size(module_path)))) {
        return false;
    }

    HANDLE process = GetCurrentProcess();
    SymSetOptions(SYMOPT_DEFERRED_LOADS | SYMOPT_FAIL_CRITICAL_ERRORS);
    if (!SymInitializeW(process, symbol_root, FALSE)) {
        set_detail(symbols, L"SymInitialize failed (%lu)", GetLastError());
        return false;
    }

    uintptr_t module_base = reinterpret_cast<uintptr_t>(module);
    DWORD64 loaded = SymLoadModuleExW(process, nullptr, module_path, nullptr,
                                      module_base, 0, nullptr, 0);
    if (!loaded) {
        set_detail(symbols, L"symbols unavailable (%lu)", GetLastError());
        SymCleanup(process);
        return false;
    }

    SymbolEnumeration enumeration{};
    enumeration.symbols = symbols;
    enumeration.module_base = module_base;
    if (!SymEnumSymbolsW(process, module_base, L"*", enum_symbol, &enumeration)) {
        set_detail(symbols, L"symbol enumeration failed (%lu)", GetLastError());
        SymUnloadModule64(process, loaded);
        SymCleanup(process);
        return false;
    }

    bool found_vftable = false;
    if (enumeration.check_size && enumeration.get_stuck_place) {
        auto* object = static_cast<BYTE*>(task_band);
        if (read_range(object, 0x100)) {
            for (size_t offset = 0; offset < 0x100;
                 offset += sizeof(void*)) {
                uintptr_t candidate{};
                memcpy(&candidate, object + offset, sizeof(candidate));
                if (!inside(rdata, candidate, sizeof(uintptr_t) * 6)) {
                    continue;
                }
                bool known = false;
                for (size_t i = 0; i < enumeration.vftable_count; ++i) {
                    if (enumeration.vftables[i] == candidate) {
                        known = true;
                        break;
                    }
                }
                auto* table = reinterpret_cast<const uintptr_t*>(candidate);
                if (known && table[3] == enumeration.check_size &&
                    table[4] == enumeration.get_stuck_place) {
                    symbols->task_list_wnd_site_vftable =
                        reinterpret_cast<void*>(candidate);
                    symbols->task_list_wnd_site_offset = offset;
                    found_vftable = true;
                    break;
                }
            }
        }
    }

    SymUnloadModule64(process, loaded);
    SymCleanup(process);
    if (!symbols->get_taskbar_host || !symbols->frame_height ||
        !symbols->decref || !found_vftable) {
        set_detail(symbols, L"private taskbar ABI symbols are incomplete");
        return false;
    }
    return true;
}

}  // namespace

bool ResolveTaskbarSymbols(HMODULE taskbar_module, void* task_band,
                           const wchar_t* symbol_root,
                           TaskbarSymbols* symbols) noexcept {
    if (!taskbar_module || !task_band || !symbols) {
        return false;
    }
    *symbols = {};
    Section text = find_section(taskbar_module, ".text");
    Section rdata = find_section(taskbar_module, ".rdata");
    if (!text.address || !rdata.address) {
        symbols->error = ERROR_NOT_FOUND;
        set_detail(symbols, L"taskbar.dll sections are unavailable");
        return false;
    }

    uintptr_t get_host = scan(text, kGetTaskbarHost);
    uintptr_t frame_height = scan(text, kFrameHeight);
    uintptr_t decref = scan(text, kDecref);
    uintptr_t check_size = scan(text, kCheckSize);
    uintptr_t get_stuck_place = scan(text, kGetStuckPlace);
    if (get_host) {
        symbols->get_taskbar_host =
            reinterpret_cast<CTaskBandGetTaskbarHost>(get_host);
    }
    if (frame_height) {
        symbols->frame_height =
            reinterpret_cast<TaskbarHostFrameHeight>(frame_height);
    }
    if (decref) {
        symbols->decref = reinterpret_cast<RefCountDecref>(decref);
    }

    bool complete =
        symbols->get_taskbar_host && symbols->frame_height && symbols->decref &&
        check_size && get_stuck_place &&
        find_vftable(task_band, text, rdata, check_size, get_stuck_place,
                     symbols);
    if (complete) {
        return true;
    }

    if (resolve_with_pdb(taskbar_module, task_band, symbol_root, rdata,
                         symbols)) {
        symbols->error = ERROR_SUCCESS;
        symbols->detail[0] = 0;
        return true;
    }
    symbols->error = ERROR_NOT_FOUND;
    if (!symbols->detail[0]) {
        set_detail(symbols, L"taskbar.dll layout is not recognized");
    }
    return false;
}

}  // namespace memory_monitor
