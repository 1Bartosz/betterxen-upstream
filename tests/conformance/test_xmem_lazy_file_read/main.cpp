/*
 * A title's own ReadFile into title memory that xmem mapped but no one has touched yet (#754).
 *
 * Contract: XMemMapPhysicalPages maps pages into an XMEM_MAPPABLE reservation (authorized GDK
 * documentation), and ReadFile writes the bytes it reads into the caller's buffer (public Win32
 * documentation). BetterXen maps a page when it is first touched (shims/xmem/physical_pages.cpp):
 * a touch by an instruction faults into xmem's handler, but ReadFile writes from the host side and
 * would fail with ERROR_NOACCESS instead. xmem points the ReadFile imports of loaded modules at a
 * wrapper that maps the buffer's untouched pages first (shims/xmem/import_hooks.cpp). This test is
 * such a module: its reads into untouched pages, synchronous and overlapped, must succeed and
 * leave the file's bytes there. Each destination is checked to be untouched (MEM_RESERVE) first.
 */
#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstring>

extern "C" {
PVOID WINAPI XMemVirtualAlloc(PVOID, SIZE_T, DWORD, uint64_t, DWORD);
BOOL WINAPI XMemAllocatePhysicalPages(uint64_t, PULONG_PTR, PULONG_PTR);
BOOL WINAPI XMemFreePhysicalPages(ULONG_PTR, PULONG_PTR);
PVOID WINAPI XMemMapPhysicalPages(PVOID, ULONG_PTR, PULONG_PTR);
}

namespace {

constexpr SIZE_T kPage = 64 * 1024;
constexpr DWORD kMem64KPages = 0x20400000;
constexpr uint64_t kXMemCpu = 0x1;
constexpr uint64_t kXMemMappable = 0x20;
constexpr DWORD kFileSize = 3 * kPage;

int g_checks = 0;

#define CHECK(condition)                                                                               \
    do {                                                                                               \
        ++g_checks;                                                                                    \
        if (!(condition)) {                                                                            \
            std::fprintf(stderr, "FAIL: test_xmem_lazy_file_read:%d: %s (Win32 error %lu)\n", __LINE__, \
                         #condition, static_cast<unsigned long>(GetLastError()));                      \
            return 1;                                                                                  \
        }                                                                                              \
    } while (false)

DWORD state_of(const void* address) {
    MEMORY_BASIC_INFORMATION region{};
    return VirtualQuery(address, &region, sizeof(region)) ? region.State : 0;
}

BYTE file_byte(size_t i) { return static_cast<BYTE>((i * 13 + i / 509) & 0xff); }

size_t first_difference(const BYTE* got, size_t from, size_t size) {
    for (size_t i = 0; i < size; ++i) {
        if (got[i] != file_byte(from + i)) return i;
    }
    return SIZE_MAX;
}

}  // namespace

int main() {
    SetErrorMode(SEM_NOGPFAULTERRORBOX);
    static BYTE content[kFileSize];
    for (size_t i = 0; i < kFileSize; ++i) content[i] = file_byte(i);
    WCHAR dir[MAX_PATH] = {};
    WCHAR path[MAX_PATH] = {};
    CHECK(GetTempPathW(MAX_PATH, dir) > 0 && GetTempFileNameW(dir, L"bxr", 0, path) != 0);
    HANDLE out = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    CHECK(out != INVALID_HANDLE_VALUE);
    DWORD written = 0;
    CHECK(WriteFile(out, content, kFileSize, &written, nullptr) && written == kFileSize);
    CloseHandle(out);

    ULONG_PTR count = 5;
    ULONG_PTR pages[5]{};
    CHECK(XMemAllocatePhysicalPages(0, &count, pages) && count == 5);
    auto* view = static_cast<BYTE*>(
        XMemVirtualAlloc(nullptr, 5 * kPage, MEM_RESERVE | kMem64KPages, kXMemMappable | kXMemCpu, PAGE_READWRITE));
    CHECK(view && XMemMapPhysicalPages(view, 5, pages) == view);
    for (int s = 0; s < 5; ++s) CHECK(state_of(view + s * kPage) == MEM_RESERVE);

    // 1. Synchronous: two pages and a bit, from 0x1000 into slot 0, across slots 0..2.
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(file != INVALID_HANDLE_VALUE);
    const DWORD sync_size = 2 * kPage + 0x800;
    DWORD got = 0;
    CHECK(ReadFile(file, view + 0x1000, sync_size, &got, nullptr) && got == sync_size);
    size_t bad = first_difference(view + 0x1000, 0, sync_size);
    if (bad != SIZE_MAX) std::fprintf(stderr, "synchronous read differs first at offset 0x%zx\n", bad);
    CHECK(bad == SIZE_MAX);
    CloseHandle(file);

    // 2. Overlapped, from file offset kPage, into slots 3 and 4.
    file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
    CHECK(file != INVALID_HANDLE_VALUE);
    OVERLAPPED overlapped{};
    overlapped.Offset = kPage;
    overlapped.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    CHECK(overlapped.hEvent);
    const DWORD async_size = kPage + kPage / 2;
    got = 0;
    BOOL ok = ReadFile(file, view + 3 * kPage + 0x200, async_size, nullptr, &overlapped);
    if (!ok && GetLastError() == ERROR_IO_PENDING) ok = GetOverlappedResult(file, &overlapped, &got, TRUE);
    else if (ok) ok = GetOverlappedResult(file, &overlapped, &got, TRUE);
    CHECK(ok && got == async_size);
    bad = first_difference(view + 3 * kPage + 0x200, kPage, async_size);
    if (bad != SIZE_MAX) std::fprintf(stderr, "overlapped read differs first at offset 0x%zx\n", bad);
    CHECK(bad == SIZE_MAX);
    CloseHandle(overlapped.hEvent);
    CloseHandle(file);

    CHECK(XMemMapPhysicalPages(view, 5, nullptr) == view);
    CHECK(XMemFreePhysicalPages(5, pages));
    DeleteFileW(path);
    std::printf("PASS: test_xmem_lazy_file_read (%d checks)\n", g_checks);
    return 0;
}
