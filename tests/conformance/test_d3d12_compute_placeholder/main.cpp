/*
 * A compute pipeline d3d12_xs cannot make on the host comes back as its null pipeline, logged,
 * without BX_NULL_RENDER (#722).
 *
 * On the console CreateComputePipelineStateX does not fail. The target build keeps the shader
 * program it is making even when it does, with no pipeline in it, and its next dispatch through that
 * program reads 32 bytes at offset 0x10 of the missing pipeline (call-site observation). So:
 *   1. CreateComputePipelineStateX with a shader the shader gate refuses returns S_OK and an object.
 *   2. The 32 bytes at offset 0x10 of that object can be read.
 *   3. SetPipelineState and Dispatch with it, executed on a queue, complete; the dispatch is skipped.
 *   4. The log records the refusal ("compute pipeline refused ... null pipeline returned") and the
 *      skipped dispatch ("Dispatch with a null pipeline bound").
 *
 * Slots: object vtables put 7 entries (IUnknown, ID3D12Object) in front of the GDK's
 * D3D12Device_Function_Table (CreateCommandAllocator 2, CreateCommandQueueX 41,
 * CreateComputePipelineStateX 55, CreateCommandListX 66) and 9 in front of
 * D3D12GraphicsCommandList_Function_Table (Close 0, Dispatch 5, SetPipelineState 16); queue:
 * 8 in front of D3D12CommandQueue_Function_Table (ExecuteCommandLists 2, Signal 8). 2 Release.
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
constexpr int kDevicePrefix = 7, kListPrefix = 9, kQueuePrefix = 8;
constexpr int kDevCreateCommandAllocator = kDevicePrefix + 2, kDevCreateCommandQueueX = kDevicePrefix + 41;
constexpr int kDevCreateComputePipelineStateX = kDevicePrefix + 55, kDevCreateCommandListX = kDevicePrefix + 66;
constexpr int kDevCreateFence = 36;   // ID3D12Device slot, as in the other tests
constexpr int kListClose = kListPrefix + 0, kListDispatch = kListPrefix + 5, kListSetPipelineState = kListPrefix + 16;
constexpr int kQueueExecuteCommandLists = kQueuePrefix + 2, kQueueSignal = kQueuePrefix + 8;
constexpr int kFenceSetEventOnCompletion = 9;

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
using CreateComputeXFn = HRESULT(STDMETHODCALLTYPE*)(void*, const D3D12_COMPUTE_PIPELINE_STATE_DESC*, UINT, const void*, REFIID,
                                                     void**);
using CreateQueueXFn = HRESULT(STDMETHODCALLTYPE*)(void*, const QueueDescX*, REFIID, void**);
using CreateAllocatorFn = HRESULT(STDMETHODCALLTYPE*)(void*, D3D12_COMMAND_LIST_TYPE, REFIID, void**);
using CreateListXFn = HRESULT(STDMETHODCALLTYPE*)(void*, const ListDescX*, void*, void*, REFIID, void**);
using CreateFenceFn = HRESULT(STDMETHODCALLTYPE*)(void*, UINT64, D3D12_FENCE_FLAGS, REFIID, void**);
using CloseFn = HRESULT(STDMETHODCALLTYPE*)(void*);
using SetPsoFn = void(STDMETHODCALLTYPE*)(void*, void*);
using DispatchFn = void(STDMETHODCALLTYPE*)(void*, UINT, UINT, UINT);
using ExecuteFn = void(STDMETHODCALLTYPE*)(void*, UINT, void* const*);
using QueueSignalFn = HRESULT(STDMETHODCALLTYPE*)(void*, void*, UINT64);
using FenceEventFn = HRESULT(STDMETHODCALLTYPE*)(void*, UINT64, HANDLE);

int g_failed = 0, g_checks = 0;
#define CHECK(cond, ...)                                                                      \
    do {                                                                                      \
        ++g_checks;                                                                           \
        if (!(cond)) {                                                                        \
            ++g_failed;                                                                       \
            std::fprintf(stderr, "FAIL: test_d3d12_compute_placeholder:%d: ", __LINE__);      \
            std::fprintf(stderr, __VA_ARGS__);                                                \
            std::fprintf(stderr, "\n");                                                       \
        }                                                                                     \
    } while (0)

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

} // namespace

int main() {
    SetEnvironmentVariableA("BX_NULL_RENDER", nullptr);   // the default path, not the debug switch
    alignas(8) unsigned char title_params[80] = {};
    const UINT version = 0x20004;   // a non-zero version selects the Xbox-layout device
    std::memcpy(title_params, &version, sizeof(version));
    void* dev = nullptr;
    HRESULT hr = D3D12XboxCreateDevice(nullptr, title_params, __uuidof(ID3D12Device), &dev);
    if (hr == E_NOINTERFACE) {
        std::printf("SKIP: test_d3d12_compute_placeholder: host lacks the Xbox-layout device interface (E_NOINTERFACE)\n");
        return 77;
    }
    CHECK(hr == S_OK && dev, "Xbox-layout device creation hr=0x%08lx", static_cast<unsigned long>(hr));
    if (!dev) return 1;
    const std::string log_before = read_log();

    // 1. A shader the gate refuses (a DXBC header with nothing after it): S_OK and an object.
    static const uint8_t kRefused[16] = {0x44, 0x58, 0x42, 0x43};
    D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
    desc.CS.pShaderBytecode = kRefused;
    desc.CS.BytecodeLength = sizeof(kRefused);
    void* pso = nullptr;
    hr = slot<CreateComputeXFn>(dev, kDevCreateComputePipelineStateX)(dev, &desc, 0, nullptr, __uuidof(ID3D12PipelineState), &pso);
    CHECK(hr == S_OK && pso != nullptr, "CreateComputePipelineStateX with a refused shader returns S_OK and an object (hr=0x%08lx)",
          static_cast<unsigned long>(hr));

    // 2. The 32 bytes the target build copies from offset 0x10 of the pipeline object.
    if (pso) {
        MEMORY_BASIC_INFORMATION mbi{};
        const auto* at = static_cast<const uint8_t*>(pso) + 0x10;
        const bool readable = VirtualQuery(at, &mbi, sizeof(mbi)) && mbi.State == MEM_COMMIT &&
                              !(mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) &&
                              at + 32 <= static_cast<const uint8_t*>(mbi.BaseAddress) + mbi.RegionSize;
        CHECK(readable, "the 32 bytes at offset 0x10 of the returned object are readable");
        uint8_t copy[32];
        if (readable) std::memcpy(copy, at, sizeof(copy));
    }

    // 3. Bound and dispatched on a queue: the work completes, the dispatch is skipped.
    const QueueDescX qdesc{D3D12_COMMAND_LIST_TYPE_DIRECT, 0, 0, 0};
    const ListDescX ldesc{D3D12_COMMAND_LIST_TYPE_DIRECT, 0, 0, 0};
    void* queue = nullptr;
    void* allocator = nullptr;
    void* list = nullptr;
    void* fence = nullptr;
    slot<CreateQueueXFn>(dev, kDevCreateCommandQueueX)(dev, &qdesc, __uuidof(ID3D12CommandQueue), &queue);
    slot<CreateAllocatorFn>(dev, kDevCreateCommandAllocator)(dev, D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator),
                                                             &allocator);
    if (allocator) {
        slot<CreateListXFn>(dev, kDevCreateCommandListX)(dev, &ldesc, allocator, nullptr, __uuidof(ID3D12GraphicsCommandList), &list);
    }
    slot<CreateFenceFn>(dev, kDevCreateFence)(dev, 0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), &fence);
    CHECK(queue && allocator && list && fence, "queue, allocator, list and fence");
    if (pso && queue && list && fence) {
        slot<SetPsoFn>(list, kListSetPipelineState)(list, pso);
        slot<DispatchFn>(list, kListDispatch)(list, 1, 1, 1);
        CHECK(slot<CloseFn>(list, kListClose)(list) == S_OK, "list Close");
        void* lists[] = {list};
        slot<ExecuteFn>(queue, kQueueExecuteCommandLists)(queue, 1, lists);
        CHECK(slot<QueueSignalFn>(queue, kQueueSignal)(queue, fence, 1) == S_OK, "queue Signal");
        HANDLE done = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        CHECK(slot<FenceEventFn>(fence, kFenceSetEventOnCompletion)(fence, 1, done) == S_OK, "fence event");
        CHECK(WaitForSingleObject(done, 5000) == WAIT_OBJECT_0, "the submission with the dispatch completes");
        CloseHandle(done);
    }

    // 4. Both are logged.
    const std::string log = read_log();
    if (!log.empty()) {
        const std::string mine = log.substr(log_before.size() <= log.size() ? log_before.size() : 0);
        CHECK(mine.find("compute pipeline refused") != std::string::npos && mine.find("null pipeline returned") != std::string::npos,
              "the refusal is logged with the null pipeline returned");
        CHECK(mine.find("Dispatch with a null pipeline bound") != std::string::npos, "the skipped dispatch is logged");
    } else {
        std::printf("note: no BX_LOG_FILE; the log checks did not run\n");
    }

    for (void* object : {fence, list, allocator, queue, pso}) {
        if (object) slot<ReleaseFn>(object, kRelease)(object);
    }
    slot<ReleaseFn>(dev, kRelease)(dev);
    if (g_failed) {
        std::fprintf(stderr, "FAIL: test_d3d12_compute_placeholder (%d of %d checks failed)\n", g_failed, g_checks);
        return 1;
    }
    std::printf("PASS: test_d3d12_compute_placeholder (%d of %d checks passed)\n", g_checks, g_checks);
    return 0;
}
