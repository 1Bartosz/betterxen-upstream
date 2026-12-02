/*
 * Conformance test: ID3D12GraphicsCommandList8::AllocateFromCommandAllocatorX (#806).
 *
 * Contract (authorized GDK d3d12_xs.h and its reference page): void* AllocateFromCommandAllocatorX(
 * UINT sizeBytes, UINT alignmentBytes) allocates memory "with the same lifetime as the associated
 * command list", for data written on the CPU timeline and read on the GPU timeline. The result "is a
 * valid GPU pointer and may be cast to D3D12_GPU_VIRTUAL_ADDRESS"; it is null only when memory is
 * unavailable. The target build's ray-tracing BVH builder throws when it gets null, and the process
 * then ends (status 99).
 *
 * Checked, from the contract alone:
 *   1. Allocations of 100 bytes at 256-byte alignment, 64 at 16, and 3 MiB at 64 KiB are non-null,
 *      aligned as asked, do not overlap, and hold what the program writes into them.
 *   2. After the list is closed, the allocator reset (its lists are done) and the list reset with
 *      it, a new allocation is non-null and writable.
 *   3. The method is not logged as an unimplemented slot.
 *
 * Slots (Xbox-layout tables, ADR 0009): 2 Release; device 9 CreateCommandAllocator,
 * 73 CreateCommandListX; command allocator 8 Reset; command list 9 Close, 10 Reset,
 * 148 AllocateFromCommandAllocatorX.
 */
#include <windows.h>
#include <d3d12.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

extern "C" __declspec(dllimport) HRESULT WINAPI D3D12XboxCreateDevice(PVOID adapter, const void* params, REFIID riid,
                                                                      void** ppv);

namespace {

constexpr int kRelease = 2;
constexpr int kDevCreateCommandAllocator = 9, kDevCreateCommandListX = 73;
constexpr int kAllocatorReset = 8, kListClose = 9, kListReset = 10, kListAllocate = 148;

int g_checks = 0, g_failed = 0;
#define CHECK(cond, ...)                                                                       \
    do {                                                                                       \
        ++g_checks;                                                                            \
        if (!(cond)) {                                                                         \
            ++g_failed;                                                                        \
            std::fprintf(stderr, "FAIL: test_d3d12_allocate_from_allocator:%d: ", __LINE__);   \
            std::fprintf(stderr, __VA_ARGS__);                                                 \
            std::fprintf(stderr, "\n");                                                        \
        }                                                                                      \
    } while (0)

template <typename Fn>
Fn slot(void* object, int index) {
    return reinterpret_cast<Fn>((*static_cast<void* const* const*>(object))[index]);
}
struct ListDescX {
    D3D12_COMMAND_LIST_TYPE Type;
    UINT Flags, NodeMask, ResourceBarrierBatchSize;
};
using ReleaseFn = ULONG(STDMETHODCALLTYPE*)(void*);
using CreateAllocatorFn = HRESULT(STDMETHODCALLTYPE*)(void*, D3D12_COMMAND_LIST_TYPE, REFIID, void**);
using CreateListXFn = HRESULT(STDMETHODCALLTYPE*)(void*, const ListDescX*, void*, void*, REFIID, void**);
using AllocatorResetFn = HRESULT(STDMETHODCALLTYPE*)(void*);
using CloseFn = HRESULT(STDMETHODCALLTYPE*)(void*);
using ListResetFn = HRESULT(STDMETHODCALLTYPE*)(void*, void*, void*);
using AllocateFn = void*(STDMETHODCALLTYPE*)(void*, UINT, UINT);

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

bool fill_and_check(void* p, size_t n, uint8_t seed) {
    auto* b = static_cast<uint8_t*>(p);
    for (size_t i = 0; i < n; ++i) b[i] = static_cast<uint8_t>(i * 13 + seed);
    for (size_t i = 0; i < n; ++i) {
        if (b[i] != static_cast<uint8_t>(i * 13 + seed)) return false;
    }
    return true;
}

} // namespace

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    alignas(8) unsigned char title_params[80] = {};
    const UINT version = 0x20004;   // a non-zero version selects the Xbox-layout device
    std::memcpy(title_params, &version, sizeof(version));
    void* dev = nullptr;
    HRESULT hr = D3D12XboxCreateDevice(nullptr, title_params, __uuidof(ID3D12Device), &dev);
    if (hr == E_NOINTERFACE) {
        std::printf("SKIP: test_d3d12_allocate_from_allocator: host lacks the Xbox-layout device interface (E_NOINTERFACE)\n");
        return 77;
    }
    CHECK(hr == S_OK && dev, "Xbox-layout device creation hr=0x%08lx", static_cast<unsigned long>(hr));
    if (!dev) return 1;
    const std::string before = read_log();

    void* allocator = nullptr;
    void* list = nullptr;
    const ListDescX ldesc{D3D12_COMMAND_LIST_TYPE_DIRECT, 0, 0, 0};
    slot<CreateAllocatorFn>(dev, kDevCreateCommandAllocator)(dev, D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator),
                                                             &allocator);
    if (allocator) {
        slot<CreateListXFn>(dev, kDevCreateCommandListX)(dev, &ldesc, allocator, nullptr, __uuidof(ID3D12GraphicsCommandList), &list);
    }
    if (!allocator || !list) {
        std::fprintf(stderr, "FAIL: test_d3d12_allocate_from_allocator: setup\n");
        return 1;
    }
    auto allocate = slot<AllocateFn>(list, kListAllocate);

    // 1. Three allocations, aligned as asked, not overlapping, writable.
    void* a = allocate(list, 100, 256);
    void* b = allocate(list, 64, 16);
    const UINT big = 3u << 20;
    void* c = allocate(list, big, 65536);
    CHECK(a && (reinterpret_cast<uintptr_t>(a) % 256) == 0, "100 bytes at 256-byte alignment: %p", a);
    CHECK(b && (reinterpret_cast<uintptr_t>(b) % 16) == 0, "64 bytes at 16-byte alignment: %p", b);
    CHECK(c && (reinterpret_cast<uintptr_t>(c) % 65536) == 0, "3 MiB at 64 KiB alignment: %p", c);
    if (a && b && c) {
        const auto ua = reinterpret_cast<uintptr_t>(a), ub = reinterpret_cast<uintptr_t>(b), uc = reinterpret_cast<uintptr_t>(c);
        CHECK((ua + 100 <= ub || ub + 64 <= ua) && (ua + 100 <= uc || uc + big <= ua) && (ub + 64 <= uc || uc + big <= ub),
              "the three allocations do not overlap");
        CHECK(fill_and_check(a, 100, 1) && fill_and_check(b, 64, 2) && fill_and_check(c, big, 3), "each allocation holds what is written");
        CHECK(static_cast<uint8_t*>(a)[0] == 1 && static_cast<uint8_t*>(a)[99] == static_cast<uint8_t>(99 * 13 + 1),
              "writing the others left the first allocation intact");
    }

    // 2. After the allocator's lists are done: reset, record again, allocate again.
    CHECK(slot<CloseFn>(list, kListClose)(list) == S_OK, "list Close");
    CHECK(slot<AllocatorResetFn>(allocator, kAllocatorReset)(allocator) == S_OK, "allocator Reset");
    CHECK(slot<ListResetFn>(list, kListReset)(list, allocator, nullptr) == S_OK, "list Reset with the allocator");
    void* d = allocate(list, 128, 64);
    CHECK(d && (reinterpret_cast<uintptr_t>(d) % 64) == 0 && fill_and_check(d, 128, 4),
          "after the reset: 128 bytes at 64-byte alignment, writable (%p)", d);

    // 3. Not an unimplemented slot.
    const std::string log = read_log();
    if (!log.empty()) {
        const std::string mine = log.substr(before.size() <= log.size() ? before.size() : 0);
        CHECK(mine.find("XboxGraphicsCommandList[148]::AllocateFromCommandAllocatorX") == std::string::npos,
              "AllocateFromCommandAllocatorX is not logged as an unimplemented slot");
    } else {
        std::printf("note: no BX_LOG_FILE; the log check did not run\n");
    }

    slot<CloseFn>(list, kListClose)(list);
    slot<ReleaseFn>(list, kRelease)(list);
    slot<ReleaseFn>(allocator, kRelease)(allocator);
    slot<ReleaseFn>(dev, kRelease)(dev);
    if (g_failed) {
        std::fprintf(stderr, "FAIL: test_d3d12_allocate_from_allocator (%d of %d checks failed)\n", g_failed, g_checks);
        return 1;
    }
    std::printf("PASS: test_d3d12_allocate_from_allocator (%d of %d checks passed)\n", g_checks, g_checks);
    return 0;
}
