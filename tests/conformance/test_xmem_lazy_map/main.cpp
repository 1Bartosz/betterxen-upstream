/*
 * Pages of an XMEM_MAPPABLE reservation are mapped on their first touch (#754).
 *
 * Contract (authorized GDK documentation of XMemMapPhysicalPages; the lazy mapping is BetterXen's
 * own, see shims/xmem/physical_pages.cpp): after XMemMapPhysicalPages(VirtualAddress, n, pages)
 * every slot shows its page, to any instruction in the process, from any thread. BetterXen records
 * the mapping and maps a slot only when it is first touched, so:
 *   1. A slot that was mapped but never touched is still the reservation's placeholder
 *      (MEM_RESERVE), and remapping it again and again changes no host mapping (bookkeeping only):
 *      it stays a placeholder, and its first touch shows the page mapped last.
 *   2. bx_xmem_query_region reports an untouched slot with its page (d3d12_xs relies on it for
 *      CopyPageMappingsBatchX) and does not map it.
 *   3. A write through one slot arrives in the page, seen through an untouched alias slot.
 *   4. Eight threads touching the same untouched slots at once all see the page's contents, and
 *      no access violation reaches the test's own handler, which runs after BetterXen's.
 *   5. An unmapped slot (NULL page array) is a genuine fault again: the test's handler sees it.
 * Without first-touch mapping, 1 and 2 fail: every mapped slot is MEM_COMMIT at once.
 */
#include <windows.h>

#include <cstdint>
#include <cstdio>

#include "bx_xmem_internal.h"

extern "C" {
PVOID WINAPI XMemVirtualAlloc(PVOID, SIZE_T, DWORD, uint64_t, DWORD);
BOOL WINAPI XMemAllocatePhysicalPages(uint64_t, PULONG_PTR, PULONG_PTR);
BOOL WINAPI XMemFreePhysicalPages(ULONG_PTR, PULONG_PTR);
PVOID WINAPI XMemMapPhysicalPages(PVOID, ULONG_PTR, PULONG_PTR);
BOOL WINAPI XMemMapPhysicalPagesScatter(PVOID*, ULONG_PTR, PULONG_PTR);
}

namespace {

constexpr SIZE_T kPage = 64 * 1024;
constexpr DWORD kMem64KPages = 0x20400000;
constexpr uint64_t kXMemCpu = 0x1;
constexpr uint64_t kXMemMappable = 0x20;

int g_checks = 0;
volatile LONG g_faults = 0;
uintptr_t g_watch_begin = 0;
uintptr_t g_watch_end = 0;

#define CHECK(condition)                                                                          \
    do {                                                                                          \
        ++g_checks;                                                                               \
        if (!(condition)) {                                                                       \
            std::fprintf(stderr, "FAIL: test_xmem_lazy_map:%d: %s (Win32 error %lu)\n", __LINE__, \
                         #condition, static_cast<unsigned long>(GetLastError()));                 \
            return 1;                                                                             \
        }                                                                                         \
    } while (false)

DWORD state_of(const void* address) {
    MEMORY_BASIC_INFORMATION region{};
    return VirtualQuery(address, &region, sizeof(region)) ? region.State : 0;
}

// Registered last, so it runs after xmem's handler: it counts the faults xmem did not resolve.
LONG CALLBACK count_faults(PEXCEPTION_POINTERS ep) {
    const EXCEPTION_RECORD& rec = *ep->ExceptionRecord;
    if (rec.ExceptionCode != EXCEPTION_ACCESS_VIOLATION || rec.NumberParameters < 2) return EXCEPTION_CONTINUE_SEARCH;
    const uintptr_t at = rec.ExceptionInformation[1];
    if (at < g_watch_begin || at >= g_watch_end) return EXCEPTION_CONTINUE_SEARCH;
    InterlockedIncrement(&g_faults);
    return EXCEPTION_CONTINUE_SEARCH;
}

struct Toucher {
    volatile uint32_t* slots[4];
    uint32_t want[4];
    volatile LONG* go;
    volatile LONG wrong;
    LONG first;
    uint32_t first_value;
    uint32_t again;
};

DWORD WINAPI touch(void* arg) {
    auto* t = static_cast<Toucher*>(arg);
    while (!*t->go) YieldProcessor();
    for (int round = 0; round < 64; ++round) {
        for (int s = 0; s < 4; ++s) {
            const uint32_t got = t->slots[s][round * 128];
            if (got != t->want[s] + static_cast<uint32_t>(round) && InterlockedIncrement(&t->wrong) == 1) {
                t->first = (s << 8) | round;
                t->first_value = got;
                t->again = t->slots[s][round * 128];
            }
        }
    }
    return 0;
}

}  // namespace

int main() {
    SetErrorMode(SEM_NOGPFAULTERRORBOX);
    ULONG_PTR count = 8;
    ULONG_PTR pages[8]{};
    CHECK(XMemAllocatePhysicalPages(0, &count, pages) && count == 8);
    auto* base = static_cast<BYTE*>(XMemVirtualAlloc(nullptr, 8 * kPage, MEM_RESERVE | kMem64KPages,
                                                     kXMemMappable | kXMemCpu, PAGE_READWRITE));
    CHECK(base);
    PVOID handler = AddVectoredExceptionHandler(0, count_faults);   // last in the chain
    CHECK(handler);
    g_watch_begin = reinterpret_cast<uintptr_t>(base);
    g_watch_end = g_watch_begin + 8 * kPage;

    // Fill pages 0..3 through slots 0..3 (touched), with a known word every 512 bytes.
    CHECK(XMemMapPhysicalPages(base, 4, pages) == base);
    for (int p = 0; p < 4; ++p) {
        auto* words = reinterpret_cast<volatile uint32_t*>(base + p * kPage);
        for (int round = 0; round < 64; ++round) words[round * 128] = 0x1a2b0000u + p * 0x100 + round;
    }
    CHECK(state_of(base) == MEM_COMMIT && state_of(base + 3 * kPage) == MEM_COMMIT);

    // 1. Slots 4..7: mapped, never touched, remapped 2000 times: still placeholders.
    ULONG_PTR forward[4] = {pages[0], pages[1], pages[2], pages[3]};
    ULONG_PTR backward[4] = {pages[3], pages[2], pages[1], pages[0]};
    CHECK(XMemMapPhysicalPages(base + 4 * kPage, 4, forward) == base + 4 * kPage);
    CHECK(state_of(base + 4 * kPage) == MEM_RESERVE && state_of(base + 7 * kPage) == MEM_RESERVE);
    const DWORD start = GetTickCount();
    for (int i = 0; i < 2000; ++i) {
        CHECK(XMemMapPhysicalPages(base + 4 * kPage, 4, (i & 1) ? forward : backward) == base + 4 * kPage);
    }
    const DWORD remap_ms = GetTickCount() - start;
    for (int s = 4; s < 8; ++s) CHECK(state_of(base + s * kPage) == MEM_RESERVE);
    // The scatter form records too.
    PVOID slot5 = base + 5 * kPage;
    ULONG_PTR page3 = pages[3];
    CHECK(XMemMapPhysicalPagesScatter(&slot5, 1, &page3));
    CHECK(state_of(slot5) == MEM_RESERVE);

    // 2. The query reports slot 4's page (forward: page 0) and slot 5's (page 3), mapping neither.
    bx_xmem_region_info_t info{};
    CHECK(bx_xmem_query_region(reinterpret_cast<uintptr_t>(base + 4 * kPage + 8), &info));
    CHECK(info.base_va == reinterpret_cast<uintptr_t>(base + 4 * kPage) && info.physical_tag == pages[0]);
    CHECK(info.size_bytes == kPage && info.protect_flags == PAGE_READWRITE && info.mem_type_flags == MEM_MAPPED);
    CHECK(bx_xmem_query_region(reinterpret_cast<uintptr_t>(slot5), &info) && info.physical_tag == pages[3]);
    CHECK(state_of(base + 4 * kPage) == MEM_RESERVE && state_of(slot5) == MEM_RESERVE);

    // 3. A write through slot 2 (page 2) is seen through slot 6, untouched, which shows page 2.
    auto* slot2 = reinterpret_cast<volatile uint32_t*>(base + 2 * kPage);
    slot2[7] = 0x600d0002u;
    CHECK(reinterpret_cast<volatile uint32_t*>(base + 6 * kPage)[7] == 0x600d0002u);
    CHECK(state_of(base + 6 * kPage) == MEM_COMMIT);
    slot2[7] = 0;

    auto regions = [&](const char* when) {
        for (int s = 4; s < 8; ++s) {
            MEMORY_BASIC_INFORMATION r{};
            VirtualQuery(base + s * kPage, &r, sizeof(r));
            std::printf("%s slot %d: base +0x%llx size 0x%llx state 0x%lx type 0x%lx protect 0x%lx\n", when, s,
                        static_cast<unsigned long long>(reinterpret_cast<BYTE*>(r.BaseAddress) - base),
                        static_cast<unsigned long long>(r.RegionSize), r.State, r.Type, r.Protect);
        }
    };
    // 4. Eight threads touch slots 4, 5, 7 (untouched) and 6 (touched) at once.
    volatile LONG go = 0;
    Toucher toucher{{reinterpret_cast<volatile uint32_t*>(base + 4 * kPage),
                     reinterpret_cast<volatile uint32_t*>(base + 5 * kPage),
                     reinterpret_cast<volatile uint32_t*>(base + 6 * kPage),
                     reinterpret_cast<volatile uint32_t*>(base + 7 * kPage)},
                    {0x1a2b0000u, 0x1a2b0300u, 0x1a2b0200u, 0x1a2b0300u},
                    &go,
                    0,
                    0,
                    0,
                    0};
    HANDLE threads[8]{};
    for (HANDLE& t : threads) {
        t = CreateThread(nullptr, 0, touch, &toucher, 0, nullptr);
        CHECK(t);
    }
    InterlockedExchange(&go, 1);
    CHECK(WaitForMultipleObjects(8, threads, TRUE, 10000) == WAIT_OBJECT_0);
    for (HANDLE t : threads) CloseHandle(t);
    if (toucher.wrong) regions("after");
    if (toucher.wrong) {
        std::printf("first wrong read: slot %ld round %ld value 0x%08lx, read again 0x%08lx, %ld wrong reads\n",
                    4 + (toucher.first >> 8), toucher.first & 0xff, static_cast<unsigned long>(toucher.first_value),
                    static_cast<unsigned long>(toucher.again), static_cast<long>(toucher.wrong));
    }
    CHECK(toucher.wrong == 0);
    CHECK(g_faults == 0);
    for (int s = 4; s < 8; ++s) CHECK(state_of(base + s * kPage) == MEM_COMMIT);

    // A touched slot remapped is unmapped back to its placeholder and shows the new page on touch.
    CHECK(XMemMapPhysicalPages(base + 4 * kPage, 1, &pages[1]) == base + 4 * kPage);
    CHECK(state_of(base + 4 * kPage) == MEM_RESERVE);
    CHECK(reinterpret_cast<volatile uint32_t*>(base + 4 * kPage)[128] == 0x1a2b0101u);

    // 5. An unmapped slot faults for real: the test's own handler, after xmem's, sees it.
    CHECK(XMemMapPhysicalPages(base + 7 * kPage, 1, nullptr) == base + 7 * kPage);
    CHECK(!bx_xmem_query_region(reinterpret_cast<uintptr_t>(base + 7 * kPage), &info));
    CHECK(IsBadReadPtr(base + 7 * kPage, 4));
    CHECK(g_faults >= 1);

    RemoveVectoredExceptionHandler(handler);
    CHECK(XMemMapPhysicalPages(base, 7, nullptr) == base);
    CHECK(XMemFreePhysicalPages(8, pages));
    std::printf("PASS: test_xmem_lazy_map (%d checks, 2000 remaps of untouched slots in %lu ms)\n", g_checks,
                static_cast<unsigned long>(remap_ms));
    return 0;
}
