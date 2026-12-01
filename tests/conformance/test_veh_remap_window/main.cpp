/*
 * A title thread reading a page of an XMEM_MAPPABLE reservation while another thread remaps a
 * different page of the same mapped run (#722, #729).
 *
 * On the console the page-table update is atomic: pages that are not remapped never disappear and
 * never show other data. xmem used to replace part of a mapped run by unmapping the run's whole
 * view and mapping the remaining pages back, so for a moment the untouched pages were gone; #722
 * made bx_runtime_veh retry such a fault in the title's own code (retry_after_remap). #729 maps
 * every page of a reservation as its own view, so a remap takes no other page out.
 *
 * The test maps four pages as one run, keeps reading page 0 from four threads of this executable
 * (the "title"), and remaps pages 1 and 2 again and again for four seconds. A vectored handler of
 * the test's own, registered ahead of bx_runtime_veh, counts every access violation on page 0, so
 * a fault the retry would hide still counts. No read may fault, and every read must return the
 * page's marker; the first wrong value and its offset are printed if one is seen.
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

uintptr_t g_stable = 0;
volatile LONG g_faults = 0;
volatile LONG g_first_wrong = -1;       // offset into page 0 of the first wrong read
volatile LONG g_first_wrong_value = 0;

LONG CALLBACK count_faults(PEXCEPTION_POINTERS ep) {
    const EXCEPTION_RECORD& rec = *ep->ExceptionRecord;
    if (rec.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && rec.NumberParameters >= 2) {
        const uintptr_t at = rec.ExceptionInformation[1];
        if (at >= g_stable && at < g_stable + kPage) InterlockedIncrement(&g_faults);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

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
            const uint32_t value = reader->stable[i * 64];
            if (value != kMarker) {
                if (InterlockedIncrement(&reader->wrong) == 1) {
                    g_first_wrong_value = static_cast<LONG>(value);
                    g_first_wrong = i * 64 * 4;
                }
            }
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
    g_stable = reinterpret_cast<uintptr_t>(base);

    // Ahead of bx_runtime_veh's handler (installed at load), so a retried fault is counted too.
    PVOID handler = AddVectoredExceptionHandler(1, count_faults);
    CHECK(handler);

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
    RemoveVectoredExceptionHandler(handler);
    std::printf("remaps=%d unguarded read batches=%ld faults=%ld wrong=%ld\n", remaps,
                static_cast<long>(reader.reads), static_cast<long>(g_faults), static_cast<long>(reader.wrong));
    if (reader.wrong) {
        std::printf("first wrong read: offset 0x%lx value 0x%08lx (marker 0x%08lx)\n",
                    static_cast<unsigned long>(g_first_wrong), static_cast<unsigned long>(g_first_wrong_value),
                    static_cast<unsigned long>(kMarker));
    }
    CHECK(remaps > 10 && reader.reads > 10);
    CHECK(g_faults == 0);
    CHECK(reader.wrong == 0);
    std::puts("PASS: test_veh_remap_window");
    return 0;
}
