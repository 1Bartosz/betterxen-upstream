// File reads into title memory that is mapped on first touch (#754).
//
// xmem maps a page of an XMEM_MAPPABLE reservation when an instruction first touches it: the
// touch faults into xmem's handler (physical_pages.cpp, lazy_fault). ReadFile writes the data from
// the host side, which does not fault but fails (ERROR_NOACCESS), so a title reading a file into a
// pool page it never touched would see the read fail. Every module loaded when xmem records its
// first mapping has its import of ReadFile pointed at read_file below, which maps the untouched
// pages of the destination and then calls ReadFile. Modules loaded later keep their import; xmem's
// own callers (XCRDAPI) touch their destination themselves.
#include <windows.h>
#include <psapi.h>

#include <cstdint>
#include <cstdio>
#include <cstring>

#include "bx_log.h"
#include "xmem_accounting.h"

namespace {

using ReadFileFn = BOOL(WINAPI*)(HANDLE, LPVOID, DWORD, LPDWORD, LPOVERLAPPED);
ReadFileFn g_read_file = nullptr;
LONG g_mapped_for_reads = 0;
LONG g_failed_reads = 0;

BOOL WINAPI read_file(HANDLE file, LPVOID buffer, DWORD size, LPDWORD read, LPOVERLAPPED overlapped) {
    if (buffer && size) {
        const size_t mapped = bx_xmem::map_untouched(reinterpret_cast<uintptr_t>(buffer), size);
        if (mapped) {
            const LONG total = InterlockedExchangeAdd(&g_mapped_for_reads, static_cast<LONG>(mapped)) +
                               static_cast<LONG>(mapped);
            if (total == static_cast<LONG>(mapped) || (total & 0xFFF) < static_cast<LONG>(mapped)) {
                char detail[96];
                std::snprintf(detail, sizeof(detail), "%ld pages mapped ahead of ReadFile so far", total);
                bx_log_emit(BX_LOG_INFO, "xmem", "lazy_map_read", detail);
            }
        }
    }
    const BOOL ok = g_read_file(file, buffer, size, read, overlapped);
    if (!ok && GetLastError() == ERROR_NOACCESS && InterlockedIncrement(&g_failed_reads) <= 8) {
        char detail[96];
        std::snprintf(detail, sizeof(detail), "ReadFile into %p (%lu bytes) failed with ERROR_NOACCESS", buffer,
                      static_cast<unsigned long>(size));
        bx_log_emit(BX_LOG_WARN, "xmem", "lazy_map_read_failed", detail);
        SetLastError(ERROR_NOACCESS);
    }
    return ok;
}

bool names_file_api(const char* dll) {
    return _stricmp(dll, "kernel32.dll") == 0 || _stricmp(dll, "kernelbase.dll") == 0 ||
           _strnicmp(dll, "api-ms-win-core-file-", 21) == 0;
}

// Points `module`'s ReadFile imports (by name, from a file API DLL) at read_file. Returns how many.
int patch_module(HMODULE module) {
    auto* base = reinterpret_cast<BYTE*>(module);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return 0;
    const IMAGE_DATA_DIRECTORY& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress || !dir.Size) return 0;
    int patched = 0;
    for (auto* desc = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); desc->Name;
         ++desc) {
        if (!names_file_api(reinterpret_cast<const char*>(base + desc->Name)) || !desc->OriginalFirstThunk) continue;
        auto* names = reinterpret_cast<const IMAGE_THUNK_DATA*>(base + desc->OriginalFirstThunk);
        auto* slots = reinterpret_cast<IMAGE_THUNK_DATA*>(base + desc->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++slots) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
            const auto* by_name = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData);
            if (std::strcmp(reinterpret_cast<const char*>(by_name->Name), "ReadFile") != 0) continue;
            DWORD old = 0;
            if (!VirtualProtect(&slots->u1.Function, sizeof(slots->u1.Function), PAGE_READWRITE, &old)) continue;
            slots->u1.Function = reinterpret_cast<ULONG_PTR>(&read_file);
            VirtualProtect(&slots->u1.Function, sizeof(slots->u1.Function), old, &old);
            ++patched;
        }
    }
    return patched;
}

}  // namespace

namespace bx_xmem {

void hook_file_reads() {
    g_read_file = reinterpret_cast<ReadFileFn>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "ReadFile")));
    if (!g_read_file) {
        bx_log_emit(BX_LOG_WARN, "xmem", "lazy_map_read_hook", "kernelbase.dll!ReadFile not found; file reads not hooked");
        return;
    }
    HMODULE modules[512];
    DWORD needed = 0;
    if (!K32EnumProcessModules(GetCurrentProcess(), modules, sizeof(modules), &needed)) return;
    const DWORD count = needed / sizeof(HMODULE) < 512 ? needed / sizeof(HMODULE) : 512;
    const HMODULE self = GetModuleHandleW(L"xmem.dll");
    int modules_patched = 0;
    int imports_patched = 0;
    for (DWORD i = 0; i < count; ++i) {
        if (modules[i] == self) continue;
        const int n = patch_module(modules[i]);
        imports_patched += n;
        modules_patched += n ? 1 : 0;
    }
    char detail[96];
    std::snprintf(detail, sizeof(detail), "ReadFile imports of %d modules (%d entries) map untouched pages first",
                  modules_patched, imports_patched);
    bx_log_emit(BX_LOG_INFO, "xmem", "lazy_map_read_hook", detail);
}

}  // namespace bx_xmem
