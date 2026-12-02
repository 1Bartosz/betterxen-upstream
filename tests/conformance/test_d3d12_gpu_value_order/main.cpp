/*
 * GPU value writes and waits in title memory, in list order (#773).
 *
 * On the console Write32/64BitValueBottomOfPipeX store a value when the GPU reaches them, and
 * Wait32/64BitValueX hold the GPU at their place until the value in memory meets the comparison
 * (authorized GDK header d3d12_xs.h and its documentation). ExecuteCommandLists only queues the work.
 *
 * Cases:
 *   1. One submission of two lists: the first writes A = 7, the second waits for A >= 7 and then
 *      writes B = 9. The wait depends on the write before it, so it must not hold the submission:
 *      the Execute call returns within 2 s and B becomes 9.
 *   2. A list waits for C == 1, a value only this test's CPU stores, then writes D = 5. The
 *      Execute call returns at once; 300 ms later D is still 0 (the GPU is held); once the test
 *      stores C = 1, D becomes 5.
 *   3. One list writes E = 1 and then E = 2: E ends at 2 (list order).
 *   4. No "not satisfied after 10 s" in the log.
 *
 * Slots: object vtables put 9 entries (IUnknown, ID3D12Object, ID3D12DeviceChild, GetType) in
 * front of the GDK's D3D12GraphicsCommandList_Function_Table (Close 0, Write32BitValueBottomOfPipeX
 * 62, Write64BitValueBottomOfPipeX 63, Wait32BitValueX 64, Wait64BitValueX 65) and 8 in front of
 * D3D12CommandQueue_Function_Table (ExecuteCommandLists 2). Device: 9 CreateCommandAllocator,
 * 48 CreateCommandQueueX, 73 CreateCommandListX; 2 Release.
 */
#include <windows.h>
#include <d3d12.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

extern "C" __declspec(dllimport) HRESULT WINAPI D3D12XboxCreateDevice(PVOID adapter, const void* params, REFIID riid,
                                                                      void** ppv);

namespace {

constexpr int kRelease = 2;
constexpr int kDevCreateCommandAllocator = 9, kDevCreateCommandQueueX = 48, kDevCreateCommandListX = 73;
constexpr int kListPrefix = 9, kQueuePrefix = 8;
constexpr int kListClose = kListPrefix + 0;
constexpr int kListWrite32Bop = kListPrefix + 62, kListWrite64Bop = kListPrefix + 63;
constexpr int kListWait32 = kListPrefix + 64, kListWait64 = kListPrefix + 65;
constexpr int kQueueExecuteCommandLists = kQueuePrefix + 2;

struct QueueDescX {
    D3D12_COMMAND_LIST_TYPE Type;
    UINT Flags, EngineOrPipeIndex, QueueIndex;
};
struct ListDescX {
    D3D12_COMMAND_LIST_TYPE Type;
    UINT Flags, NodeMask, ResourceBarrierBatchSize;
};

template <typename Fn>
Fn slot(void* object, int index) {
    return reinterpret_cast<Fn>((*static_cast<void* const* const*>(object))[index]);
}
using ReleaseFn = ULONG(STDMETHODCALLTYPE*)(void*);
using CreateQueueXFn = HRESULT(STDMETHODCALLTYPE*)(void*, const QueueDescX*, REFIID, void**);
using CreateAllocatorFn = HRESULT(STDMETHODCALLTYPE*)(void*, D3D12_COMMAND_LIST_TYPE, REFIID, void**);
using CreateListXFn = HRESULT(STDMETHODCALLTYPE*)(void*, const ListDescX*, void*, void*, REFIID, void**);
using CloseFn = HRESULT(STDMETHODCALLTYPE*)(void*);
using Write32Fn = void(STDMETHODCALLTYPE*)(void*, D3D12_GPU_VIRTUAL_ADDRESS, UINT, UINT, UINT);
using Write64Fn = void(STDMETHODCALLTYPE*)(void*, D3D12_GPU_VIRTUAL_ADDRESS, UINT64, UINT, UINT);
using Wait32Fn = void(STDMETHODCALLTYPE*)(void*, D3D12_GPU_VIRTUAL_ADDRESS, D3D12_COMPARISON_FUNC, UINT, UINT, UINT);
using Wait64Fn = void(STDMETHODCALLTYPE*)(void*, D3D12_GPU_VIRTUAL_ADDRESS, D3D12_COMPARISON_FUNC, UINT64, UINT);
using ExecuteFn = void(STDMETHODCALLTYPE*)(void*, UINT, void* const*);

int g_failed = 0, g_checks = 0;
#define CHECK(cond, ...)                                                                    \
    do {                                                                                    \
        ++g_checks;                                                                         \
        if (!(cond)) {                                                                      \
            ++g_failed;                                                                     \
            std::fprintf(stderr, "FAIL: test_d3d12_gpu_value_order:%d: ", __LINE__);        \
            std::fprintf(stderr, __VA_ARGS__);                                              \
            std::fprintf(stderr, "\n");                                                     \
        }                                                                                   \
    } while (0)

double now_ms() {
    static LARGE_INTEGER f{};
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return static_cast<double>(c.QuadPart) * 1000.0 / static_cast<double>(f.QuadPart);
}

// Waits up to `limit_ms` for `cell` to hold `want`.
template <typename T>
bool becomes(volatile T* cell, T want, double limit_ms) {
    const double start = now_ms();
    while (*cell != want) {
        if (now_ms() - start > limit_ms) return false;
        Sleep(1);
    }
    return true;
}

std::string read_log() {
    char path[MAX_PATH];
    const DWORD n = GetEnvironmentVariableA("BX_LOG_FILE", path, sizeof(path));
    if (n == 0 || n >= sizeof(path)) return {};
    std::string text;
    if (FILE* f = std::fopen(path, "rb")) {
        char buffer[4096];
        size_t got;
        while ((got = std::fread(buffer, 1, sizeof(buffer), f)) > 0) text.append(buffer, got);
        std::fclose(f);
    }
    return text;
}

void* make_list(void* dev, void** allocator) {
    const ListDescX ldesc{D3D12_COMMAND_LIST_TYPE_DIRECT, 0, 0, 0};
    void* list = nullptr;
    slot<CreateAllocatorFn>(dev, kDevCreateCommandAllocator)(dev, D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator),
                                                             allocator);
    if (*allocator) {
        slot<CreateListXFn>(dev, kDevCreateCommandListX)(dev, &ldesc, *allocator, nullptr, __uuidof(ID3D12GraphicsCommandList),
                                                         &list);
    }
    return list;
}

} // namespace

int main() {
    alignas(8) unsigned char title_params[80] = {};
    const UINT version = 0x20004;   // a non-zero version selects the Xbox-layout device
    std::memcpy(title_params, &version, sizeof(version));
    void* dev = nullptr;
    HRESULT hr = D3D12XboxCreateDevice(nullptr, title_params, __uuidof(ID3D12Device), &dev);
    if (hr == E_NOINTERFACE) {
        std::printf("SKIP: test_d3d12_gpu_value_order: host lacks the Xbox-layout device interface (E_NOINTERFACE)\n");
        return 77;
    }
    CHECK(hr == S_OK && dev, "Xbox-layout device creation hr=0x%08lx", static_cast<unsigned long>(hr));
    if (!dev) return 1;

    const QueueDescX qdesc{D3D12_COMMAND_LIST_TYPE_DIRECT, 0, 0, 0};
    void* queue = nullptr;
    slot<CreateQueueXFn>(dev, kDevCreateCommandQueueX)(dev, &qdesc, __uuidof(ID3D12CommandQueue), &queue);
    CHECK(queue != nullptr, "CreateCommandQueueX");
    void* allocators[4] = {};
    void* lists[4] = {};
    for (int i = 0; i < 4; ++i) {
        lists[i] = make_list(dev, &allocators[i]);
        CHECK(lists[i] != nullptr, "command list %d", i);
    }
    if (!queue || !lists[0] || !lists[1] || !lists[2] || !lists[3]) return 1;

    // Title memory: plain committed pages, as the console's CPU-visible memory.
    auto* cells = static_cast<volatile uint64_t*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    CHECK(cells != nullptr, "VirtualAlloc");
    if (!cells) return 1;
    volatile uint64_t* a = cells + 0;
    volatile uint64_t* b = cells + 1;
    volatile uint32_t* c = reinterpret_cast<volatile uint32_t*>(cells + 2);
    volatile uint32_t* d = reinterpret_cast<volatile uint32_t*>(cells + 3);
    volatile uint32_t* e = reinterpret_cast<volatile uint32_t*>(cells + 4);
    auto va = [](volatile void* p) { return static_cast<D3D12_GPU_VIRTUAL_ADDRESS>(reinterpret_cast<uintptr_t>(p)); };
    const auto execute = slot<ExecuteFn>(queue, kQueueExecuteCommandLists);
    const std::string log_before = read_log();

    // 1. A write, then in the next list of the same submission a wait on it and another write.
    slot<Write64Fn>(lists[0], kListWrite64Bop)(lists[0], va(a), 7, 0, 0);
    CHECK(slot<CloseFn>(lists[0], kListClose)(lists[0]) == S_OK, "list 0 Close");
    slot<Wait64Fn>(lists[1], kListWait64)(lists[1], va(a), D3D12_COMPARISON_FUNC_GREATER_EQUAL, 7, 0);
    slot<Write64Fn>(lists[1], kListWrite64Bop)(lists[1], va(b), 9, 0, 0);
    CHECK(slot<CloseFn>(lists[1], kListClose)(lists[1]) == S_OK, "list 1 Close");
    void* first[2] = {lists[0], lists[1]};
    double t0 = now_ms();
    execute(queue, 2, first);
    const double case1_ms = now_ms() - t0;
    CHECK(case1_ms < 2000, "case 1: a wait on a write earlier in the submission held Execute for %.0f ms", case1_ms);
    CHECK(becomes(b, uint64_t{9}, 5000), "case 1: B never became 9 (B=%llu)", static_cast<unsigned long long>(*b));
    CHECK(*a == 7, "case 1: A=%llu, expected 7", static_cast<unsigned long long>(*a));

    // 2. A wait on a value only the CPU stores: Execute returns, the GPU is held until then.
    slot<Wait32Fn>(lists[2], kListWait32)(lists[2], va(c), D3D12_COMPARISON_FUNC_EQUAL, 1, 0xFFFFFFFFu, 0);
    slot<Write32Fn>(lists[2], kListWrite32Bop)(lists[2], va(d), 5, 0, 0);
    CHECK(slot<CloseFn>(lists[2], kListClose)(lists[2]) == S_OK, "list 2 Close");
    t0 = now_ms();
    execute(queue, 1, &lists[2]);
    const double case2_ms = now_ms() - t0;
    CHECK(case2_ms < 2000, "case 2: Execute waited %.0f ms for a value the CPU stores later", case2_ms);
    Sleep(300);
    CHECK(*d == 0, "case 2: D=%u before C was stored; the wait did not hold the work after it", *d);
    InterlockedExchange(reinterpret_cast<volatile LONG*>(c), 1);
    CHECK(becomes(d, 5u, 5000), "case 2: D never became 5 after C was stored (D=%u)", *d);

    // 3. Two writes to one address in one list land in list order.
    slot<Write32Fn>(lists[3], kListWrite32Bop)(lists[3], va(e), 1, 0, 0);
    slot<Write32Fn>(lists[3], kListWrite32Bop)(lists[3], va(e), 2, 0, 0);
    CHECK(slot<CloseFn>(lists[3], kListClose)(lists[3]) == S_OK, "list 3 Close");
    execute(queue, 1, &lists[3]);
    CHECK(becomes(e, 2u, 5000), "case 3: E=%u, expected 2", *e);

    // 5. A two-queue handshake: queue 0's list writes F, then waits for G, then writes H; queue 1's
    // list waits for F, then writes G. On the console this completes at once. Treating every wait
    // as at its list's start made queue 0 wait for G before writing F: each queue held the other
    // until the 10 s release (seen on the target build).
    void* queue1 = nullptr;
    slot<CreateQueueXFn>(dev, kDevCreateCommandQueueX)(dev, &qdesc, __uuidof(ID3D12CommandQueue), &queue1);
    void* hs_allocators[2] = {};
    void* hs_lists[2] = {make_list(dev, &hs_allocators[0]), make_list(dev, &hs_allocators[1])};
    CHECK(queue1 && hs_lists[0] && hs_lists[1], "case 5: second queue and lists");
    volatile uint64_t* f = cells + 5;
    volatile uint64_t* g = cells + 6;
    volatile uint64_t* h = cells + 7;
    double case5_ms = -1;
    if (queue1 && hs_lists[0] && hs_lists[1]) {
        slot<Write64Fn>(hs_lists[0], kListWrite64Bop)(hs_lists[0], va(f), 1, 0, 0);
        slot<Wait64Fn>(hs_lists[0], kListWait64)(hs_lists[0], va(g), D3D12_COMPARISON_FUNC_GREATER_EQUAL, 1, 0);
        slot<Write64Fn>(hs_lists[0], kListWrite64Bop)(hs_lists[0], va(h), 1, 0, 0);
        CHECK(slot<CloseFn>(hs_lists[0], kListClose)(hs_lists[0]) == S_OK, "case 5: list on queue 0 Close");
        slot<Wait64Fn>(hs_lists[1], kListWait64)(hs_lists[1], va(f), D3D12_COMPARISON_FUNC_GREATER_EQUAL, 1, 0);
        slot<Write64Fn>(hs_lists[1], kListWrite64Bop)(hs_lists[1], va(g), 1, 0, 0);
        CHECK(slot<CloseFn>(hs_lists[1], kListClose)(hs_lists[1]) == S_OK, "case 5: list on queue 1 Close");
        const ULONGLONG t0 = GetTickCount64();
        execute(queue, 1, &hs_lists[0]);
        slot<ExecuteFn>(queue1, kQueueExecuteCommandLists)(queue1, 1, &hs_lists[1]);
        CHECK(becomes(h, uint64_t{1}, 3000), "case 5: the handshake did not complete within 3 s (F=%llu G=%llu H=%llu)",
              static_cast<unsigned long long>(*f), static_cast<unsigned long long>(*g), static_cast<unsigned long long>(*h));
        case5_ms = static_cast<double>(GetTickCount64() - t0);
        CHECK(*f == 1 && *g == 1, "case 5: F=%llu G=%llu, expected 1 and 1", static_cast<unsigned long long>(*f),
              static_cast<unsigned long long>(*g));
    }

    // 4. No wait ran into the 10 s limit.
    const std::string log = read_log();
    if (!log.empty()) {
        const std::string mine = log.substr(log_before.size() <= log.size() ? log_before.size() : 0);
        CHECK(mine.find("not satisfied after 10 s") == std::string::npos, "case 4: a wait ran into the 10 s limit (see the log)");
    } else {
        std::printf("note: no BX_LOG_FILE; case 4 did not run\n");
    }

    std::printf("case 1 Execute: %.1f ms, case 2 Execute: %.1f ms, case 5 handshake: %.0f ms\n", case1_ms, case2_ms, case5_ms);
    for (int i = 1; i >= 0; --i) {
        if (hs_lists[i]) slot<ReleaseFn>(hs_lists[i], kRelease)(hs_lists[i]);
        if (hs_allocators[i]) slot<ReleaseFn>(hs_allocators[i], kRelease)(hs_allocators[i]);
    }
    if (queue1) slot<ReleaseFn>(queue1, kRelease)(queue1);
    for (int i = 3; i >= 0; --i) {
        slot<ReleaseFn>(lists[i], kRelease)(lists[i]);
        slot<ReleaseFn>(allocators[i], kRelease)(allocators[i]);
    }
    slot<ReleaseFn>(queue, kRelease)(queue);
    slot<ReleaseFn>(dev, kRelease)(dev);
    if (g_failed) {
        std::fprintf(stderr, "FAIL: test_d3d12_gpu_value_order (%d of %d checks failed)\n", g_failed, g_checks);
        return 1;
    }
    std::printf("PASS: test_d3d12_gpu_value_order (%d of %d checks passed)\n", g_checks, g_checks);
    return 0;
}
