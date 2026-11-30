/*
 * Conformance test: ID3D12GraphicsCommandList::CopyTextureRegionX (Xbox-layout slot 85).
 *
 * Contract (Xbox Series GDK d3d12_xs.h): CopyTextureRegionX(pDst, DstX, DstY, DstZ, pSrc, pSrcBox,
 * Flags) is CopyTextureRegion plus D3D12XBOX_COPY_FLAGS, which steer the console's compression
 * metadata (resummarize HTILE 0x10, force decompress 0x60, propagate color clear 0x400). The
 * host keeps no such metadata, so the copy is the PC one whatever the flags.
 *
 * A 64x64 target is cleared green with a red 16x16 square at (8, 8). Through slot 85 the test
 * copies the square's box into a 16x16 readback footprint (with flags 0x60), and the whole
 * texture into a second footprint at DstX = 0 (flags 0). Expected: the first readback is all red,
 * the second green with the red square at (8, 8). A stub that records nothing leaves both empty.
 *
 * Slots (Xbox-layout tables, ADR 0009): 2 Release; device 9 CreateCommandAllocator,
 * 14 CreateDescriptorHeap, 20 CreateRenderTargetView, 27 CreateCommittedResource, 36 CreateFence,
 * 48 CreateCommandQueueX, 73 CreateCommandListX; resource 8 Map; descriptor heap 9
 * GetCPUDescriptorHandleForHeapStart; command list 9 Close, 26 ResourceBarrier,
 * 52 ClearRenderTargetView, 85 CopyTextureRegionX; queue 10 ExecuteCommandLists, 16 Signal; fence 9
 * SetEventOnCompletion.
 */
#include <windows.h>
#include <d3d12.h>

#include <cstdint>
#include <cstdio>
#include <cstring>

extern "C" __declspec(dllimport) HRESULT WINAPI D3D12XboxCreateDevice(PVOID adapter, const void* params, REFIID riid,
                                                                      void** ppv);

namespace {

constexpr int kRelease = 2;
constexpr int kDevCreateCommandAllocator = 9, kDevCreateDescriptorHeap = 14, kDevCreateRenderTargetView = 20;
constexpr int kDevCreateCommittedResource = 27, kDevCreateFence = 36, kDevCreateCommandQueueX = 48, kDevCreateCommandListX = 73;
constexpr int kResMap = 8, kHeapGetCpuStart = 9;
constexpr int kListClose = 9, kListResourceBarrier = 26, kListClearRenderTargetView = 52, kListCopyTextureRegionX = 85;
constexpr int kQueueExecuteCommandLists = 10, kQueueSignal = 16, kFenceSetEventOnCompletion = 9;
constexpr UINT kForceDecompress = 0x60;   // D3D12XBOX_COPY_FLAG_FORCE_DECOMPRESS
constexpr UINT kSize = 64, kSquare = 16, kAt = 8;
constexpr UINT kPitch = 256;   // the texture data pitch alignment; 64 * 4 = 256

int g_checks = 0, g_failed = 0;
#define CHECK(cond, ...)                                                              \
    do {                                                                              \
        ++g_checks;                                                                   \
        if (!(cond)) {                                                                \
            ++g_failed;                                                               \
            std::fprintf(stderr, "FAIL: test_d3d12_copy_texture_region_x:%d: ", __LINE__); \
            std::fprintf(stderr, __VA_ARGS__);                                        \
            std::fprintf(stderr, "\n");                                               \
        }                                                                             \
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
using CreateFenceFn = HRESULT(STDMETHODCALLTYPE*)(void*, UINT64, D3D12_FENCE_FLAGS, REFIID, void**);
using CreateHeapFn = HRESULT(STDMETHODCALLTYPE*)(void*, const D3D12_DESCRIPTOR_HEAP_DESC*, REFIID, void**);
using HeapStartFn = D3D12_CPU_DESCRIPTOR_HANDLE(STDMETHODCALLTYPE*)(void*);
using CreateRtvFn = void(STDMETHODCALLTYPE*)(void*, void*, const D3D12_RENDER_TARGET_VIEW_DESC*, D3D12_CPU_DESCRIPTOR_HANDLE);
using MapFn = HRESULT(STDMETHODCALLTYPE*)(void*, UINT, const D3D12_RANGE*, void**);
using CloseFn = HRESULT(STDMETHODCALLTYPE*)(void*);
using BarrierFn = UINT(STDMETHODCALLTYPE*)(void*, UINT, const D3D12_RESOURCE_BARRIER*);
using ClearFn = void(STDMETHODCALLTYPE*)(void*, D3D12_CPU_DESCRIPTOR_HANDLE, const FLOAT*, UINT, const D3D12_RECT*);
using CopyRegionXFn = void(STDMETHODCALLTYPE*)(void*, const D3D12_TEXTURE_COPY_LOCATION*, UINT, UINT, UINT,
                                               const D3D12_TEXTURE_COPY_LOCATION*, const D3D12_BOX*, UINT);
using ExecuteFn = void(STDMETHODCALLTYPE*)(void*, UINT, void* const*);
using QueueSignalFn = HRESULT(STDMETHODCALLTYPE*)(void*, void*, UINT64);
using FenceEventFn = HRESULT(STDMETHODCALLTYPE*)(void*, UINT64, HANDLE);

bool red(const uint8_t* p) { return p[0] > 200 && p[1] < 40 && p[2] < 40 && p[3] > 200; }
bool green(const uint8_t* p) { return p[0] < 40 && p[1] > 200 && p[2] < 40 && p[3] > 200; }

}  // namespace

int main() {
    alignas(8) unsigned char title_params[80] = {};
    const UINT version = 0x20004;   // a non-zero version selects the Xbox-layout device
    std::memcpy(title_params, &version, sizeof(version));
    void* dev = nullptr;
    HRESULT hr = D3D12XboxCreateDevice(nullptr, title_params, __uuidof(ID3D12Device), &dev);
    if (hr == E_NOINTERFACE) {
        std::printf("SKIP: test_d3d12_copy_texture_region_x: host lacks the Xbox-layout device interface (E_NOINTERFACE)\n");
        return 77;
    }
    CHECK(hr == S_OK && dev, "Xbox-layout device creation hr=0x%08lx", static_cast<unsigned long>(hr));
    if (!dev) return 1;

    const QueueDescX qdesc{D3D12_COMMAND_LIST_TYPE_DIRECT, 0, 0, 0};
    const ListDescX ldesc{D3D12_COMMAND_LIST_TYPE_DIRECT, 0, 0, 0};
    void *queue = nullptr, *allocator = nullptr, *list = nullptr, *fence = nullptr;
    slot<CreateQueueXFn>(dev, kDevCreateCommandQueueX)(dev, &qdesc, __uuidof(ID3D12CommandQueue), &queue);
    slot<CreateAllocatorFn>(dev, kDevCreateCommandAllocator)(dev, D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator),
                                                             &allocator);
    slot<CreateListXFn>(dev, kDevCreateCommandListX)(dev, &ldesc, allocator, nullptr, __uuidof(ID3D12GraphicsCommandList), &list);
    slot<CreateFenceFn>(dev, kDevCreateFence)(dev, 0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), &fence);

    D3D12_HEAP_PROPERTIES default_heap{}, readback_heap{};
    default_heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    readback_heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC tex{};
    tex.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    tex.Width = kSize;
    tex.Height = kSize;
    tex.DepthOrArraySize = 1;
    tex.MipLevels = 1;
    tex.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    tex.SampleDesc.Count = 1;
    tex.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    D3D12_RESOURCE_DESC buf{};
    buf.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    buf.Width = static_cast<UINT64>(kPitch) * kSize;
    buf.Height = 1;
    buf.DepthOrArraySize = 1;
    buf.MipLevels = 1;
    buf.SampleDesc.Count = 1;
    buf.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    auto committed = slot<CreateCommittedFn>(dev, kDevCreateCommittedResource);
    void *target = nullptr, *box_readback = nullptr, *full_readback = nullptr;
    hr = committed(dev, &default_heap, D3D12_HEAP_FLAG_NONE, &tex, D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr,
                   __uuidof(ID3D12Resource), &target);
    CHECK(hr == S_OK && target, "render target hr=0x%08lx", static_cast<unsigned long>(hr));
    hr = committed(dev, &readback_heap, D3D12_HEAP_FLAG_NONE, &buf, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                   __uuidof(ID3D12Resource), &box_readback);
    CHECK(hr == S_OK && box_readback, "box readback hr=0x%08lx", static_cast<unsigned long>(hr));
    hr = committed(dev, &readback_heap, D3D12_HEAP_FLAG_NONE, &buf, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                   __uuidof(ID3D12Resource), &full_readback);
    CHECK(hr == S_OK && full_readback, "full readback hr=0x%08lx", static_cast<unsigned long>(hr));
    D3D12_DESCRIPTOR_HEAP_DESC heap_desc{};
    heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    heap_desc.NumDescriptors = 1;
    void* rtv_heap = nullptr;
    hr = slot<CreateHeapFn>(dev, kDevCreateDescriptorHeap)(dev, &heap_desc, __uuidof(ID3D12DescriptorHeap), &rtv_heap);
    CHECK(hr == S_OK && rtv_heap, "RTV heap hr=0x%08lx", static_cast<unsigned long>(hr));
    if (!queue || !allocator || !list || !fence || !target || !box_readback || !full_readback || !rtv_heap) {
        std::fprintf(stderr, "FAIL: test_d3d12_copy_texture_region_x: setup\n");
        return 1;
    }
    const D3D12_CPU_DESCRIPTOR_HANDLE rtv = slot<HeapStartFn>(rtv_heap, kHeapGetCpuStart)(rtv_heap);
    slot<CreateRtvFn>(dev, kDevCreateRenderTargetView)(dev, target, nullptr, rtv);

    // Green everywhere, red in the 16x16 square at (8, 8).
    const FLOAT g[4] = {0, 1, 0, 1}, r[4] = {1, 0, 0, 1};
    const D3D12_RECT square{kAt, kAt, kAt + kSquare, kAt + kSquare};
    slot<ClearFn>(list, kListClearRenderTargetView)(list, rtv, g, 0, nullptr);
    slot<ClearFn>(list, kListClearRenderTargetView)(list, rtv, r, 1, &square);
    D3D12_RESOURCE_BARRIER to_copy{};
    to_copy.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    to_copy.Transition.pResource = static_cast<ID3D12Resource*>(target);
    to_copy.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    to_copy.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    to_copy.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
    slot<BarrierFn>(list, kListResourceBarrier)(list, 1, &to_copy);

    D3D12_TEXTURE_COPY_LOCATION src{};
    src.pResource = static_cast<ID3D12Resource*>(target);
    src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    D3D12_TEXTURE_COPY_LOCATION box_dst{};
    box_dst.pResource = static_cast<ID3D12Resource*>(box_readback);
    box_dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    box_dst.PlacedFootprint.Footprint = {DXGI_FORMAT_R8G8B8A8_UNORM, kSquare, kSquare, 1, kPitch};
    const D3D12_BOX box{kAt, kAt, 0, kAt + kSquare, kAt + kSquare, 1};
    auto copy_x = slot<CopyRegionXFn>(list, kListCopyTextureRegionX);
    copy_x(list, &box_dst, 0, 0, 0, &src, &box, kForceDecompress);
    D3D12_TEXTURE_COPY_LOCATION full_dst = box_dst;
    full_dst.pResource = static_cast<ID3D12Resource*>(full_readback);
    full_dst.PlacedFootprint.Footprint = {DXGI_FORMAT_R8G8B8A8_UNORM, kSize, kSize, 1, kPitch};
    copy_x(list, &full_dst, 0, 0, 0, &src, nullptr, 0);
    CHECK(slot<CloseFn>(list, kListClose)(list) == S_OK, "list Close");

    void* lists[] = {list};
    slot<ExecuteFn>(queue, kQueueExecuteCommandLists)(queue, 1, lists);
    CHECK(slot<QueueSignalFn>(queue, kQueueSignal)(queue, fence, 1) == S_OK, "queue Signal");
    HANDLE done = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    CHECK(slot<FenceEventFn>(fence, kFenceSetEventOnCompletion)(fence, 1, done) == S_OK, "fence event");
    CHECK(WaitForSingleObject(done, 10000) == WAIT_OBJECT_0, "GPU work completes");
    CloseHandle(done);

    void *box_pixels = nullptr, *full_pixels = nullptr;
    CHECK(slot<MapFn>(box_readback, kResMap)(box_readback, 0, nullptr, &box_pixels) == S_OK && box_pixels, "box readback Map");
    CHECK(slot<MapFn>(full_readback, kResMap)(full_readback, 0, nullptr, &full_pixels) == S_OK && full_pixels, "full readback Map");
    if (!box_pixels || !full_pixels) return 1;
    const auto* bp = static_cast<const uint8_t*>(box_pixels);
    const auto* fp = static_cast<const uint8_t*>(full_pixels);

    unsigned box_red = 0;
    for (UINT y = 0; y < kSquare; ++y) {
        for (UINT x = 0; x < kSquare; ++x) box_red += red(bp + y * kPitch + x * 4) ? 1 : 0;
    }
    CHECK(box_red == kSquare * kSquare, "the box copy (flags 0x60) holds the red square: %u of %u pixels red", box_red,
          kSquare * kSquare);
    unsigned full_ok = 0;
    for (UINT y = 0; y < kSize; ++y) {
        for (UINT x = 0; x < kSize; ++x) {
            const bool in_square = x >= kAt && x < kAt + kSquare && y >= kAt && y < kAt + kSquare;
            const uint8_t* p = fp + y * kPitch + x * 4;
            full_ok += (in_square ? red(p) : green(p)) ? 1 : 0;
        }
    }
    CHECK(full_ok == kSize * kSize, "the whole-texture copy (flags 0) matches the target: %u of %u pixels", full_ok, kSize * kSize);

    void* const objects[] = {rtv_heap, full_readback, box_readback, target, fence, list, allocator, queue, dev};
    for (void* object : objects) slot<ReleaseFn>(object, kRelease)(object);
    std::printf("%s: test_d3d12_copy_texture_region_x (%d of %d checks passed)\n", g_failed ? "FAIL" : "PASS", g_checks - g_failed,
                g_checks);
    return g_failed ? 1 : 0;
}
