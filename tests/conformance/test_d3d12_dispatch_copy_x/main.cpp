/*
 * Conformance test: DispatchX and CopyResourceX (Xbox-layout command-list slots 80 and 86).
 *
 * Contract (authorized GDK d3d12_xs.h and reference pages): DispatchX(x, y, z, Flags) is Dispatch
 * with D3D12XBOX_DISPATCH_FLAGS; CopyResourceX(dst, src, Flags) is CopyResource with
 * D3D12XBOX_COPY_FLAGS ("copies the entire contents of the source resource to the destination").
 * Both were stubs; the target build calls them once it leaves its loading screen.
 *
 * Checked, from the contract and the program alone:
 *   1. CopyResourceX copies a 64 KiB pattern from an upload buffer into a readback buffer.
 *   2. With a compute pipeline the shim refuses bound (it comes back as the null pipeline, #722),
 *      DispatchX with flags 0 and with USE_THREAD_DIMENSIONS (0x20) records nothing harmful: the
 *      list executes and completes, and the dispatches are skipped as Dispatch's are.
 *   3. Neither method is logged as an unimplemented slot.
 *
 * Slots (Xbox-layout tables, ADR 0009): 2 Release; device 9 CreateCommandAllocator,
 * 27 CreateCommittedResource, 36 CreateFence, 48 CreateCommandQueueX, 62 CreateComputePipelineStateX,
 * 73 CreateCommandListX; resource 8 Map; command list 9 Close, 25 SetPipelineState, 80 DispatchX,
 * 86 CopyResourceX; queue 10 ExecuteCommandLists, 16 Signal; fence 9 SetEventOnCompletion.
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
constexpr int kDevCreateCommandAllocator = 9, kDevCreateCommittedResource = 27, kDevCreateFence = 36;
constexpr int kDevCreateCommandQueueX = 48, kDevCreateComputePipelineStateX = 62, kDevCreateCommandListX = 73;
constexpr int kResMap = 8;
constexpr int kListClose = 9, kListSetPipelineState = 25, kListDispatchX = 80, kListCopyResourceX = 86;
constexpr int kQueueExecuteCommandLists = 10, kQueueSignal = 16, kFenceSetEventOnCompletion = 9;
constexpr UINT64 kBytes = 64 * 1024;

int g_checks = 0, g_failed = 0;
#define CHECK(cond, ...)                                                                  \
    do {                                                                                  \
        ++g_checks;                                                                       \
        if (!(cond)) {                                                                    \
            ++g_failed;                                                                   \
            std::fprintf(stderr, "FAIL: test_d3d12_dispatch_copy_x:%d: ", __LINE__);      \
            std::fprintf(stderr, __VA_ARGS__);                                            \
            std::fprintf(stderr, "\n");                                                   \
        }                                                                                 \
    } while (0)

template <typename Fn>
Fn slot(void* object, int index) {
    return reinterpret_cast<Fn>((*static_cast<void* const* const*>(object))[index]);
}
struct QueueDescX {
    D3D12_COMMAND_LIST_TYPE Type;
    UINT Flags, EngineOrPipeIndex, QueueIndex;
};
struct ListDescX {
    D3D12_COMMAND_LIST_TYPE Type;
    UINT Flags, NodeMask, ResourceBarrierBatchSize;
};
using ReleaseFn = ULONG(STDMETHODCALLTYPE*)(void*);
using CreateQueueXFn = HRESULT(STDMETHODCALLTYPE*)(void*, const QueueDescX*, REFIID, void**);
using CreateAllocatorFn = HRESULT(STDMETHODCALLTYPE*)(void*, D3D12_COMMAND_LIST_TYPE, REFIID, void**);
using CreateListXFn = HRESULT(STDMETHODCALLTYPE*)(void*, const ListDescX*, void*, void*, REFIID, void**);
using CreateCommittedFn = HRESULT(STDMETHODCALLTYPE*)(void*, const D3D12_HEAP_PROPERTIES*, D3D12_HEAP_FLAGS,
                                                      const D3D12_RESOURCE_DESC*, D3D12_RESOURCE_STATES,
                                                      const D3D12_CLEAR_VALUE*, REFIID, void**);
using CreateComputeXFn = HRESULT(STDMETHODCALLTYPE*)(void*, const D3D12_COMPUTE_PIPELINE_STATE_DESC*, UINT, const void*, REFIID,
                                                     void**);
using CreateFenceFn = HRESULT(STDMETHODCALLTYPE*)(void*, UINT64, D3D12_FENCE_FLAGS, REFIID, void**);
using MapFn = HRESULT(STDMETHODCALLTYPE*)(void*, UINT, const D3D12_RANGE*, void**);
using CloseFn = HRESULT(STDMETHODCALLTYPE*)(void*);
using SetPsoFn = void(STDMETHODCALLTYPE*)(void*, void*);
using DispatchXFn = void(STDMETHODCALLTYPE*)(void*, UINT, UINT, UINT, UINT);
using CopyResourceXFn = void(STDMETHODCALLTYPE*)(void*, void*, void*, UINT);
using ExecuteFn = void(STDMETHODCALLTYPE*)(void*, UINT, void* const*);
using QueueSignalFn = HRESULT(STDMETHODCALLTYPE*)(void*, void*, UINT64);
using FenceEventFn = HRESULT(STDMETHODCALLTYPE*)(void*, UINT64, HANDLE);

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
    setvbuf(stdout, nullptr, _IONBF, 0);
    SetEnvironmentVariableA("BX_NULL_RENDER", nullptr);
    alignas(8) unsigned char title_params[80] = {};
    const UINT version = 0x20004;
    std::memcpy(title_params, &version, sizeof(version));
    void* dev = nullptr;
    HRESULT hr = D3D12XboxCreateDevice(nullptr, title_params, __uuidof(ID3D12Device), &dev);
    if (hr == E_NOINTERFACE) {
        std::printf("SKIP: test_d3d12_dispatch_copy_x: host lacks the Xbox-layout device interface (E_NOINTERFACE)\n");
        return 77;
    }
    CHECK(hr == S_OK && dev, "Xbox-layout device creation hr=0x%08lx", static_cast<unsigned long>(hr));
    if (!dev) return 1;
    const std::string before = read_log();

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

    D3D12_HEAP_PROPERTIES upload_heap{}, readback_heap{};
    upload_heap.Type = D3D12_HEAP_TYPE_UPLOAD;
    readback_heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC buf{};
    buf.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    buf.Width = kBytes;
    buf.Height = 1;
    buf.DepthOrArraySize = 1;
    buf.MipLevels = 1;
    buf.SampleDesc.Count = 1;
    buf.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    auto committed = slot<CreateCommittedFn>(dev, kDevCreateCommittedResource);
    void* src = nullptr;
    void* dst = nullptr;
    committed(dev, &upload_heap, D3D12_HEAP_FLAG_NONE, &buf, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, __uuidof(ID3D12Resource), &src);
    committed(dev, &readback_heap, D3D12_HEAP_FLAG_NONE, &buf, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, __uuidof(ID3D12Resource), &dst);

    // A compute pipeline the shader gate refuses: the null pipeline comes back (#722).
    static const uint8_t kRefused[16] = {0x44, 0x58, 0x42, 0x43};
    D3D12_COMPUTE_PIPELINE_STATE_DESC cdesc{};
    cdesc.CS.pShaderBytecode = kRefused;
    cdesc.CS.BytecodeLength = sizeof(kRefused);
    void* pso = nullptr;
    slot<CreateComputeXFn>(dev, kDevCreateComputePipelineStateX)(dev, &cdesc, 0, nullptr, __uuidof(ID3D12PipelineState), &pso);
    if (!queue || !allocator || !list || !fence || !src || !dst || !pso) {
        std::fprintf(stderr, "FAIL: test_d3d12_dispatch_copy_x: setup\n");
        return 1;
    }
    void* mapped = nullptr;
    CHECK(slot<MapFn>(src, kResMap)(src, 0, nullptr, &mapped) == S_OK && mapped, "upload Map");
    if (mapped) {
        for (UINT64 i = 0; i < kBytes; ++i) static_cast<uint8_t*>(mapped)[i] = static_cast<uint8_t>(i * 11 + 5);
    }

    slot<CopyResourceXFn>(list, kListCopyResourceX)(list, dst, src, 0x60);   // flags steer compression metadata only
    slot<SetPsoFn>(list, kListSetPipelineState)(list, pso);
    slot<DispatchXFn>(list, kListDispatchX)(list, 2, 1, 1, 0);
    slot<DispatchXFn>(list, kListDispatchX)(list, 64, 1, 1, 0x20);
    CHECK(slot<CloseFn>(list, kListClose)(list) == S_OK, "list Close");
    void* lists[] = {list};
    slot<ExecuteFn>(queue, kQueueExecuteCommandLists)(queue, 1, lists);
    CHECK(slot<QueueSignalFn>(queue, kQueueSignal)(queue, fence, 1) == S_OK, "queue Signal");
    HANDLE done = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    CHECK(slot<FenceEventFn>(fence, kFenceSetEventOnCompletion)(fence, 1, done) == S_OK, "fence event");
    CHECK(WaitForSingleObject(done, 5000) == WAIT_OBJECT_0, "the list with the copy and both dispatches completes");
    CloseHandle(done);

    void* data = nullptr;
    const D3D12_RANGE all{0, static_cast<SIZE_T>(kBytes)};
    CHECK(slot<MapFn>(dst, kResMap)(dst, 0, &all, &data) == S_OK && data, "readback Map");
    UINT64 wrong = 0;
    if (data) {
        for (UINT64 i = 0; i < kBytes; ++i) {
            if (static_cast<const uint8_t*>(data)[i] != static_cast<uint8_t>(i * 11 + 5)) ++wrong;
        }
    }
    CHECK(data && wrong == 0, "CopyResourceX copied the whole buffer (%llu of %llu bytes differ)", static_cast<unsigned long long>(wrong),
          static_cast<unsigned long long>(kBytes));

    const std::string log = read_log();
    if (!log.empty()) {
        const std::string mine = log.substr(before.size() <= log.size() ? before.size() : 0);
        CHECK(mine.find("XboxGraphicsCommandList[80]::DispatchX") == std::string::npos, "DispatchX is not an unimplemented slot");
        CHECK(mine.find("XboxGraphicsCommandList[86]::CopyResourceX") == std::string::npos, "CopyResourceX is not an unimplemented slot");
        CHECK(mine.find("null pipeline bound") != std::string::npos, "the dispatches with the null pipeline are skipped, as Dispatch's are");
    } else {
        std::printf("note: no BX_LOG_FILE; the log checks did not run\n");
    }

    for (void* object : {pso, dst, src, fence, list, allocator, queue}) slot<ReleaseFn>(object, kRelease)(object);
    slot<ReleaseFn>(dev, kRelease)(dev);
    if (g_failed) {
        std::fprintf(stderr, "FAIL: test_d3d12_dispatch_copy_x (%d of %d checks failed)\n", g_failed, g_checks);
        return 1;
    }
    std::printf("PASS: test_d3d12_dispatch_copy_x (%d of %d checks passed)\n", g_checks, g_checks);
    return 0;
}
