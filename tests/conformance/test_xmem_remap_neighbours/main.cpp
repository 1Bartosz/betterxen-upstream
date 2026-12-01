/*
 * Remapping part of a mapped run of physical pages leaves the run's other pages mapped (#729).
 *
 * Contract (authorized GDK documentation of XMemMapPhysicalPages, and the console's page tables):
 * XMemMapPhysicalPages(VirtualAddress, NumberOfPages, PageArray) maps the given pages at the given
 * 64 KB slots of an XMEM_MAPPABLE reservation, replacing what was mapped there. Pages outside
 * those slots are not part of the call: they stay mapped, with their contents, throughout. The
 * console updates its page tables in place, so a thread reading such a page never faults and
 * never sees other data.
 *
 * The test maps four pages with one call (one run), fills pages 0 and 3 with markers, and keeps
 * reading both from four threads while the main thread remaps slots 1 and 2 to other pages again
 * and again for three seconds. A vectored handler registered by the test itself, ahead of
 * BetterXen's runtime (which retries title faults during a remap, #722), counts every access
 * violation on pages 0 and 3. Both the faults and the reads that see anything but the marker must
 * be zero, with no remap of slots 1 and 2 before the readers start.
 */
#include <windows.h>

#include <cstdint>
#include <cstdio>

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
constexpr uint32_t kMarker0 = 0x5eed0000;
constexpr uint32_t kMarker3 = 0x5eed0003;

uintptr_t g_page0 = 0;
uintptr_t g_page3 = 0;
volatile LONG g_faults = 0;
volatile LONG g_first_wrong = -1;       // byte offset from page 0 of the first wrong read
volatile LONG g_first_wrong_value = 0;

void note_wrong(volatile LONG* wrong, LONG offset, uint32_t value) {
    if (InterlockedIncrement(wrong) == 1) {
        g_first_wrong_value = static_cast<LONG>(value);
        g_first_wrong = offset;
    }
}

LONG CALLBACK count_faults(PEXCEPTION_POINTERS ep) {
    const EXCEPTION_RECORD& rec = *ep->ExceptionRecord;
    if (rec.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && rec.NumberParameters >= 2) {
        const uintptr_t at = rec.ExceptionInformation[1];
        if ((at >= g_page0 && at < g_page0 + kPage) || (at >= g_page3 && at < g_page3 + kPage)) {
            InterlockedIncrement(&g_faults);
        }
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

struct Reader {
    volatile uint32_t* page0;
    volatile uint32_t* page3;
    volatile LONG stop;
    volatile LONG batches;
    volatile LONG wrong;
};

DWORD WINAPI read_untouched(void* arg) {
    auto* r = static_cast<Reader*>(arg);
    while (!r->stop) {
        for (int i = 0; i < 256; ++i) {
            const uint32_t v0 = r->page0[i * 64];
            const uint32_t v3 = r->page3[i * 64];
            if (v0 != kMarker0) note_wrong(&r->wrong, i * 256, v0);
            if (v3 != kMarker3) note_wrong(&r->wrong, static_cast<LONG>(3 * kPage) + i * 256, v3);
        }
        InterlockedIncrement(&r->batches);
    }
    return 0;
}

#define CHECK(condition)                                                                          \
    do {                                                                                          \
        if (!(condition)) {                                                                       \
            std::fprintf(stderr, "FAIL: test_xmem_remap_neighbours:%d: %s (Win32 error %lu)\n",   \
                         __LINE__, #condition, static_cast<unsigned long>(GetLastError()));       \
            return 1;                                                                             \
        }                                                                                         \
    } while (false)

}  // namespace

int main() {
    SetErrorMode(SEM_NOGPFAULTERRORBOX);
    ULONG_PTR count = 6;
    ULONG_PTR pages[6]{};
    CHECK(XMemAllocatePhysicalPages(0, &count, pages) && count == 6);
    auto* base = static_cast<BYTE*>(XMemVirtualAlloc(nullptr, 4 * kPage, MEM_RESERVE | kMem64KPages,
                                                     kXMemMappable | kXMemCpu, PAGE_READWRITE));
    CHECK(base);
    CHECK(XMemMapPhysicalPages(base, 4, pages) == base);   // one call, one run of four pages
    g_page0 = reinterpret_cast<uintptr_t>(base);
    g_page3 = reinterpret_cast<uintptr_t>(base + 3 * kPage);
    auto* page0 = reinterpret_cast<volatile uint32_t*>(base);
    auto* page3 = reinterpret_cast<volatile uint32_t*>(base + 3 * kPage);
    for (int i = 0; i < 256; ++i) {
        page0[i * 64] = kMarker0;
        page3[i * 64] = kMarker3;
    }

    PVOID handler = AddVectoredExceptionHandler(1, count_faults);
    CHECK(handler);
    Reader reader{page0, page3, 0, 0, 0};
    HANDLE threads[4]{};
    for (HANDLE& t : threads) {
        t = CreateThread(nullptr, 0, read_untouched, &reader, 0, nullptr);
        CHECK(t);
    }
    ULONG_PTR a[2] = {pages[4], pages[5]};
    ULONG_PTR b[2] = {pages[1], pages[2]};
    const DWORD start = GetTickCount();
    int remaps = 0;
    while (GetTickCount() - start < 3000) {
        CHECK(XMemMapPhysicalPages(base + kPage, 2, (remaps & 1) ? b : a) == base + kPage);
        ++remaps;
    }
    InterlockedExchange(&reader.stop, 1);
    CHECK(WaitForMultipleObjects(4, threads, TRUE, 10000) == WAIT_OBJECT_0);
    for (HANDLE t : threads) CloseHandle(t);
    RemoveVectoredExceptionHandler(handler);
    std::printf("remaps=%d read batches=%ld faults=%ld wrong=%ld\n", remaps, static_cast<long>(reader.batches),
                static_cast<long>(g_faults), static_cast<long>(reader.wrong));
    if (reader.wrong) {
        std::printf("first wrong read: offset 0x%lx value 0x%08lx\n", static_cast<unsigned long>(g_first_wrong),
                    static_cast<unsigned long>(g_first_wrong_value));
    }
    CHECK(remaps > 100 && reader.batches > 100);
    CHECK(g_faults == 0);
    CHECK(reader.wrong == 0);

    // The remapped slots hold the pages last mapped there, and the untouched ones kept theirs.
    CHECK(XMemMapPhysicalPages(base + kPage, 2, b) == base + kPage);
    CHECK(page0[0] == kMarker0 && page3[0] == kMarker3);
    CHECK(XMemMapPhysicalPages(base, 4, nullptr) == base);
    CHECK(XMemFreePhysicalPages(6, pages));
    std::puts("PASS: test_xmem_remap_neighbours");
    return 0;
}
