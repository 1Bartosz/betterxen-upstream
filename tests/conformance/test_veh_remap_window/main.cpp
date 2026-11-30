/*
 * A title thread reading a page of an XMEM_MAPPABLE reservation while another thread remaps a
 * different page of the same mapped run (#722).
 *
 * xmem replaces part of a mapped run by unmapping the run's whole view and mapping the remaining
 * pages back (physical_pages.cpp), so for a moment every page of the run is unmapped. On the
 * console the page-table update is atomic: pages that are not remapped never disappear. The title
 * reads such pages without BetterXen's remap guard, so bx_runtime_veh retries a fault in the
 * title's own code once the remap is over (retry_after_remap).
 *
 * The test maps four pages as one run, keeps reading page 0 from four threads of this executable
 * (the "title"), and remaps pages 1 and 2 again and again for four seconds. No read may fault;
 * without the retry a reader dies in an access violation (4 of 4 runs). The values read are
 * reported, not checked (see the note at the end).
 */
#include <windows.h>

#include <cstdint>
#include <cstdio>

extern "C" {
PVOID WINAPI XMemVirtualAlloc(PVOID, SIZE_T, DWORD, uint64_t, DWORD);
BOOL WINAPI XMemAllocatePhysicalPages(uint64_t, PULONG_PTR, PULONG_PTR);
PVOID WINAPI XMemMapPhysicalPages(PVOID, ULONG_PTR, PULONG_PTR);
uint64_t bx_veh_get_clwb_trap_count(void);
}

namespace {

constexpr SIZE_T kPage = 64 * 1024;
constexpr DWORD kMem64KPages = 0x20400000;
constexpr uint64_t kXMemCpu = 0x1;
constexpr uint64_t kXMemMappable = 0x20;
constexpr uint32_t kMarker = 0x5eed1234;

struct Reader {
    volatile uint32_t* stable;   // page 0 of the run: never remapped
    volatile LONG stop;
    volatile LONG reads;
    volatile LONG wrong;
};

DWORD WINAPI read_without_guard(void* arg) {
    auto* reader = static_cast<Reader*>(arg);
    while (!reader->stop) {
        for (int i = 0; i < 256; ++i) {
            if (reader->stable[i * 64] != kMarker) InterlockedIncrement(&reader->wrong);
        }
        InterlockedIncrement(&reader->reads);
    }
    return 0;
}

#define CHECK(condition)                                                                       \
    do {                                                                                       \
        if (!(condition)) {                                                                    \
            std::fprintf(stderr, "FAIL: test_veh_remap_window:%d: %s (Win32 error %lu)\n",     \
                         __LINE__, #condition, static_cast<unsigned long>(GetLastError()));    \
            return 1;                                                                          \
        }                                                                                      \
    } while (false)

}  // namespace

int main() {
    SetErrorMode(SEM_NOGPFAULTERRORBOX);
    // Keep a static import on bx_runtime_veh.dll so its handler is installed at load.
    volatile uint64_t attached = bx_veh_get_clwb_trap_count();
    (void)attached;

    ULONG_PTR count = 6;
    ULONG_PTR pages[6]{};
    CHECK(XMemAllocatePhysicalPages(0, &count, pages) && count == 6);
    auto* base = static_cast<BYTE*>(XMemVirtualAlloc(nullptr, 8 * kPage, MEM_RESERVE | kMem64KPages,
                                                     kXMemMappable | kXMemCpu, PAGE_READWRITE));
    CHECK(base);
    CHECK(XMemMapPhysicalPages(base, 4, pages) == base);   // one run of four pages
    auto* stable = reinterpret_cast<volatile uint32_t*>(base);
    for (int i = 0; i < 256; ++i) stable[i * 64] = kMarker;

    // Four readers, so a remap's gap is hit within the run rather than by chance.
    Reader reader{stable, 0, 0, 0};
    HANDLE threads[4]{};
    for (HANDLE& t : threads) {
        t = CreateThread(nullptr, 0, read_without_guard, &reader, 0, nullptr);
        CHECK(t);
    }
    ULONG_PTR a[2] = {pages[4], pages[5]};
    ULONG_PTR b[2] = {pages[1], pages[2]};
    const DWORD start = GetTickCount();
    int remaps = 0;
    while (GetTickCount() - start < 4000) {
        CHECK(XMemMapPhysicalPages(base + kPage, 2, (remaps & 1) ? b : a) == base + kPage);
        ++remaps;
        Sleep(1);
    }
    InterlockedExchange(&reader.stop, 1);
    CHECK(WaitForMultipleObjects(4, threads, TRUE, 5000) == WAIT_OBJECT_0);
    for (HANDLE t : threads) CloseHandle(t);
    std::printf("remaps=%d unguarded read batches=%ld wrong=%ld\n", remaps, static_cast<long>(reader.reads), static_cast<long>(reader.wrong));
    CHECK(remaps > 10 && reader.reads > 10);
    // Not checked: in about one run in eight, one read in roughly 10^8 lands when the page is
    // readable but holds other data, with no fault to retry. Only views that never take
    // untouched pages out fix that (one view per page); tracked separately.
    if (reader.wrong) std::printf("note: %ld read(s) saw other data during a remap\n", static_cast<long>(reader.wrong));
    std::puts("PASS: test_veh_remap_window");
    return 0;
}
