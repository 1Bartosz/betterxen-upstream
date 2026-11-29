/*
 * Conformance test: index and vertex data bound from plain title memory are drawn.
 *
 * Contract: on the console a GPU virtual address is the title's own address and the GPU reads
 * the memory when the commands execute. A title binds index and vertex data it keeps in plain
 * memory, with no Direct3D resource created for it, and may write that data after it has
 * recorded the draw (observed in a project-authorized target build: its UI layer draws from a
 * 1.1 MiB vertex ring and a 384 KiB index ring bound this way).
 *
 * The test renders into a 128x128 target through an Xbox-layout device and reads the pixels back:
 *   - first submission: an indexed triangle whose vertices and indices live in VirtualAlloc
 *     memory and are written only AFTER the draw was recorded, before the list is submitted;
 *   - second submission (a second list): the same bindings after the vertex data changed, so
 *     the copy must be made at every submission, not once when the buffer was created;
 *   - a view that starts inside the first range and a non-indexed draw from it.
 * Without the fix the bindings are left empty (or, before that, crashed the host) and nothing
 * is drawn.
 *
 * Slots (Xbox-layout tables, ADR 0009): as in test_d3d12_rect_list, plus command list 47
 * IASetIndexBuffer.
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
constexpr int kDevCreateCommandAllocator = 9, kDevCreateGraphicsPipelineState = 10, kDevCreateDescriptorHeap = 14;
constexpr int kDevCreateRootSignature = 16, kDevCreateRenderTargetView = 20, kDevCreateCommittedResource = 27;
constexpr int kDevCreateFence = 36, kDevCreateCommandQueueX = 48, kDevCreateCommandListX = 73;
constexpr int kResMap = 8, kResGetGpuVirtualAddress = 11, kHeapGetCpuStart = 9;
constexpr int kListClose = 9, kListDrawInstanced = 12, kListDrawIndexedInstanced = 13, kListCopyTextureRegion = 16;
constexpr int kListIASetPrimitiveTopology = 20, kListRSSetViewports = 21, kListRSSetScissorRects = 22;
constexpr int kListSetPipelineState = 25, kListResourceBarrier = 26, kListSetGraphicsRootSignature = 34;
constexpr int kListIASetIndexBuffer = 47, kListIASetVertexBuffers = 48, kListOMSetRenderTargets = 50;
constexpr int kListClearRenderTargetView = 52;
constexpr int kQueueExecuteCommandLists = 10, kQueueSignal = 16, kFenceSetEventOnCompletion = 9;

constexpr UINT kSize = 128;

int g_checks = 0;
int g_failed = 0;

#define CHECK(cond, ...)                                                           \
    do {                                                                           \
        ++g_checks;                                                                \
        if (!(cond)) {                                                             \
            ++g_failed;                                                            \
            std::fprintf(stderr, "FAIL: test_d3d12_title_memory_geometry:%d: ", __LINE__);     \
            std::fprintf(stderr, __VA_ARGS__);                                     \
            std::fprintf(stderr, "\n");                                            \
        }                                                                          \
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
using CreateRootFn = HRESULT(STDMETHODCALLTYPE*)(void*, UINT, const void*, SIZE_T, REFIID, void**);
using CreateRtvFn = void(STDMETHODCALLTYPE*)(void*, void*, const D3D12_RENDER_TARGET_VIEW_DESC*, D3D12_CPU_DESCRIPTOR_HANDLE);
using CreatePsoFn = HRESULT(STDMETHODCALLTYPE*)(void*, const D3D12_GRAPHICS_PIPELINE_STATE_DESC*, REFIID, void**);
using MapFn = HRESULT(STDMETHODCALLTYPE*)(void*, UINT, const D3D12_RANGE*, void**);
using GetGpuVaFn = D3D12_GPU_VIRTUAL_ADDRESS(STDMETHODCALLTYPE*)(void*);
using CloseFn = HRESULT(STDMETHODCALLTYPE*)(void*);
using DrawFn = void(STDMETHODCALLTYPE*)(void*, UINT, UINT, UINT, UINT);
using DrawIndexedFn = void(STDMETHODCALLTYPE*)(void*, UINT, UINT, UINT, INT, UINT);
using CopyTextureFn = void(STDMETHODCALLTYPE*)(void*, const D3D12_TEXTURE_COPY_LOCATION*, UINT, UINT, UINT,
                                               const D3D12_TEXTURE_COPY_LOCATION*, const D3D12_BOX*);
using TopologyFn = void(STDMETHODCALLTYPE*)(void*, D3D12_PRIMITIVE_TOPOLOGY);
using ViewportsFn = void(STDMETHODCALLTYPE*)(void*, UINT, const D3D12_VIEWPORT*);
using ScissorsFn = void(STDMETHODCALLTYPE*)(void*, UINT, const D3D12_RECT*);
using SetObjectFn = void(STDMETHODCALLTYPE*)(void*, void*);
using BarrierFn = UINT(STDMETHODCALLTYPE*)(void*, UINT, const D3D12_RESOURCE_BARRIER*);
using SetVbFn = void(STDMETHODCALLTYPE*)(void*, UINT, UINT, const D3D12_VERTEX_BUFFER_VIEW*);
using SetIbFn = void(STDMETHODCALLTYPE*)(void*, const D3D12_INDEX_BUFFER_VIEW*);
using SetTargetsFn = void(STDMETHODCALLTYPE*)(void*, UINT, const D3D12_CPU_DESCRIPTOR_HANDLE*, BOOL,
                                              const D3D12_CPU_DESCRIPTOR_HANDLE*);
using ClearFn = void(STDMETHODCALLTYPE*)(void*, D3D12_CPU_DESCRIPTOR_HANDLE, const FLOAT*, UINT, const D3D12_RECT*);
using ExecuteFn = void(STDMETHODCALLTYPE*)(void*, UINT, void* const*);
using QueueSignalFn = HRESULT(STDMETHODCALLTYPE*)(void*, void*, UINT64);
using FenceEventFn = HRESULT(STDMETHODCALLTYPE*)(void*, UINT64, HANDLE);

using D3DCompileFn = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const void*, void*, LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**,
                                      ID3DBlob**);
using SerializeRootFn = HRESULT(WINAPI*)(const D3D12_VERSIONED_ROOT_SIGNATURE_DESC*, ID3DBlob**, ID3DBlob**);

const char kShader[] =
    "struct V { float4 pos : SV_Position; float4 col : COLOR; };\n"
    "V vs(float2 p : POSITION, float4 c : COLOR) { V o; o.pos = float4(p, 0.0f, 1.0f); o.col = c; return o; }\n"
    "float4 ps(V i) : SV_Target0 { return i.col; }\n";

ID3DBlob* compile(const char* entry, const char* target) {
    HMODULE compiler = LoadLibraryA("d3dcompiler_47.dll");
    auto fn = compiler ? reinterpret_cast<D3DCompileFn>(reinterpret_cast<void*>(GetProcAddress(compiler, "D3DCompile"))) : nullptr;
    if (!fn) return nullptr;
    ID3DBlob* code = nullptr;
    ID3DBlob* errors = nullptr;
    const HRESULT hr = fn(kShader, sizeof(kShader) - 1, "title_memory_geometry", nullptr, nullptr, entry, target, 0, 0, &code, &errors);
    if (FAILED(hr) && errors) std::fprintf(stderr, "D3DCompile(%s): %s\n", entry, static_cast<const char*>(errors->GetBufferPointer()));
    if (errors) errors->Release();
    return SUCCEEDED(hr) ? code : nullptr;
}

struct Vertex {
    float x, y;
    float r, g, b, a;
};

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

size_t count_of(const std::string& text, const char* needle) {
    size_t n = 0;
    for (size_t pos = text.find(needle); pos != std::string::npos; pos = text.find(needle, pos + 1)) ++n;
    return n;
}

struct Pixel {
    int r, g, b;
};

const uint8_t* g_pixels = nullptr;
constexpr UINT kRowPitch = kSize * 4;   // 512: a multiple of the 256-byte texture data pitch alignment

Pixel at(UINT x, UINT y) {
    const uint8_t* p = g_pixels + static_cast<size_t>(y) * kRowPitch + static_cast<size_t>(x) * 4;
    return {p[0], p[1], p[2]};
}

bool is_clear(Pixel p) { return p.r < 40 && p.g > 215 && p.b < 40; }   // the clear colour is green

/* Pixels of the half-open quadrant [x0, x0+64) x [y0, y0+64) that still show the clear colour. */
unsigned clear_pixels(UINT x0, UINT y0) {
    unsigned n = 0;
    for (UINT y = y0; y < y0 + kSize / 2; ++y) {
        for (UINT x = x0; x < x0 + kSize / 2; ++x) n += is_clear(at(x, y)) ? 1 : 0;
    }
    return n;
}

} // namespace

int main() {
    alignas(8) unsigned char title_params[80] = {};
    const UINT version = 0x20004;   // a non-zero version selects the Xbox-layout device
    std::memcpy(title_params, &version, sizeof(version));
    void* dev = nullptr;
    HRESULT hr = D3D12XboxCreateDevice(nullptr, title_params, __uuidof(ID3D12Device), &dev);
    if (hr == E_NOINTERFACE) {
        std::printf("SKIP: test_d3d12_title_memory_geometry: host lacks the Xbox-layout device interface (E_NOINTERFACE)\n");
        return 77;
    }
    CHECK(hr == S_OK && dev != nullptr, "Xbox-layout device creation hr=0x%08lx", static_cast<unsigned long>(hr));
    if (!dev) return 1;

    HMODULE d3d12 = LoadLibraryA("d3d12.dll");
    auto serialize = d3d12 ? reinterpret_cast<SerializeRootFn>(
                                 reinterpret_cast<void*>(GetProcAddress(d3d12, "D3D12SerializeVersionedRootSignature")))
                           : nullptr;
    ID3DBlob* vs = compile("vs", "vs_5_0");
    ID3DBlob* ps = compile("ps", "ps_5_0");
    if (!serialize || !vs || !ps) {
        std::printf("SKIP: test_d3d12_title_memory_geometry: no shader compiler or root-signature serializer in this bottle\n");
        return 77;
    }

    const QueueDescX qdesc{D3D12_COMMAND_LIST_TYPE_DIRECT, 0, 0, 0};
    const ListDescX ldesc{D3D12_COMMAND_LIST_TYPE_DIRECT, 0, 0, 0};
    void* queue = nullptr;
    void* allocators[2] = {};
    void* lists[2] = {};
    void* fence = nullptr;
    slot<CreateQueueXFn>(dev, kDevCreateCommandQueueX)(dev, &qdesc, __uuidof(ID3D12CommandQueue), &queue);
    for (int i = 0; i < 2; ++i) {
        slot<CreateAllocatorFn>(dev, kDevCreateCommandAllocator)(dev, D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                                 __uuidof(ID3D12CommandAllocator), &allocators[i]);
        slot<CreateListXFn>(dev, kDevCreateCommandListX)(dev, &ldesc, allocators[i], nullptr, __uuidof(ID3D12GraphicsCommandList),
                                                         &lists[i]);
    }
    slot<CreateFenceFn>(dev, kDevCreateFence)(dev, 0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), &fence);

    D3D12_VERSIONED_ROOT_SIGNATURE_DESC root_desc{};
    root_desc.Version = D3D_ROOT_SIGNATURE_VERSION_1_0;
    root_desc.Desc_1_0.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
    ID3DBlob* root_blob = nullptr;
    hr = serialize(&root_desc, &root_blob, nullptr);
    void* root = nullptr;
    if (SUCCEEDED(hr) && root_blob) {
        hr = slot<CreateRootFn>(dev, kDevCreateRootSignature)(dev, 0, root_blob->GetBufferPointer(), root_blob->GetBufferSize(),
                                                              __uuidof(ID3D12RootSignature), &root);
    }
    CHECK(hr == S_OK && root, "CreateRootSignature hr=0x%08lx", static_cast<unsigned long>(hr));

    const D3D12_INPUT_ELEMENT_DESC elements[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 8, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
    };
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
    pd.pRootSignature = static_cast<ID3D12RootSignature*>(root);
    pd.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
    pd.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
    pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    pd.SampleMask = UINT_MAX;
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pd.RasterizerState.DepthClipEnable = TRUE;
    pd.InputLayout = {elements, 2};
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pd.NumRenderTargets = 1;
    pd.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
    pd.SampleDesc.Count = 1;
    void* pipeline = nullptr;
    hr = slot<CreatePsoFn>(dev, kDevCreateGraphicsPipelineState)(dev, &pd, __uuidof(ID3D12PipelineState), &pipeline);
    CHECK(hr == S_OK && pipeline, "CreateGraphicsPipelineState hr=0x%08lx", static_cast<unsigned long>(hr));

    D3D12_HEAP_PROPERTIES default_heap{}, readback_heap{};
    default_heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    readback_heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC target_desc{};
    target_desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    target_desc.Width = kSize;
    target_desc.Height = kSize;
    target_desc.DepthOrArraySize = 1;
    target_desc.MipLevels = 1;
    target_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    target_desc.SampleDesc.Count = 1;
    target_desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    D3D12_RESOURCE_DESC buffer_desc{};
    buffer_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    buffer_desc.Width = static_cast<UINT64>(kRowPitch) * kSize;
    buffer_desc.Height = 1;
    buffer_desc.DepthOrArraySize = 1;
    buffer_desc.MipLevels = 1;
    buffer_desc.SampleDesc.Count = 1;
    buffer_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    void* target = nullptr;
    void* readbacks[2] = {};
    auto committed = slot<CreateCommittedFn>(dev, kDevCreateCommittedResource);
    hr = committed(dev, &default_heap, D3D12_HEAP_FLAG_NONE, &target_desc, D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr,
                   __uuidof(ID3D12Resource), &target);
    CHECK(hr == S_OK && target, "render target hr=0x%08lx", static_cast<unsigned long>(hr));
    for (int i = 0; i < 2; ++i) {
        hr = committed(dev, &readback_heap, D3D12_HEAP_FLAG_NONE, &buffer_desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                       __uuidof(ID3D12Resource), &readbacks[i]);
        CHECK(hr == S_OK && readbacks[i], "readback buffer %d hr=0x%08lx", i, static_cast<unsigned long>(hr));
    }
    D3D12_DESCRIPTOR_HEAP_DESC heap_desc{};
    heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    heap_desc.NumDescriptors = 1;
    void* rtv_heap = nullptr;
    hr = slot<CreateHeapFn>(dev, kDevCreateDescriptorHeap)(dev, &heap_desc, __uuidof(ID3D12DescriptorHeap), &rtv_heap);
    CHECK(hr == S_OK && rtv_heap, "RTV heap hr=0x%08lx", static_cast<unsigned long>(hr));

    // Plain title memory for the geometry: no Direct3D resource is ever created for it.
    constexpr size_t kVertexBytes = 64 * 1024, kIndexBytes = 4096;
    auto* vertex_memory = static_cast<Vertex*>(VirtualAlloc(nullptr, kVertexBytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    auto* index_memory = static_cast<uint16_t*>(VirtualAlloc(nullptr, kIndexBytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!queue || !allocators[0] || !allocators[1] || !lists[0] || !lists[1] || !fence || !root || !pipeline || !target ||
        !readbacks[0] || !readbacks[1] || !rtv_heap || !vertex_memory || !index_memory) {
        std::fprintf(stderr, "FAIL: test_d3d12_title_memory_geometry: setup\n");
        return 1;
    }
    const D3D12_CPU_DESCRIPTOR_HANDLE rtv = slot<HeapStartFn>(rtv_heap, kHeapGetCpuStart)(rtv_heap);
    slot<CreateRtvFn>(dev, kDevCreateRenderTargetView)(dev, target, nullptr, rtv);

    const std::string before = read_log();
    const size_t stubs_before = count_of(before, "title memory without a host buffer");

    const auto vertex_va = reinterpret_cast<D3D12_GPU_VIRTUAL_ADDRESS>(vertex_memory);
    const auto index_va = reinterpret_cast<D3D12_GPU_VIRTUAL_ADDRESS>(index_memory);
    const D3D12_VERTEX_BUFFER_VIEW whole{vertex_va, static_cast<UINT>(kVertexBytes), sizeof(Vertex)};
    // A second view that starts 8 vertices into the same memory, as a ring allocator hands out.
    const D3D12_VERTEX_BUFFER_VIEW tail{vertex_va + 8 * sizeof(Vertex), static_cast<UINT>(kVertexBytes - 8 * sizeof(Vertex)),
                                        sizeof(Vertex)};
    const D3D12_INDEX_BUFFER_VIEW ibv{index_va, static_cast<UINT>(kIndexBytes), DXGI_FORMAT_R16_UINT};
    const D3D12_VIEWPORT viewport{0, 0, static_cast<float>(kSize), static_cast<float>(kSize), 0, 1};
    const D3D12_RECT scissor{0, 0, static_cast<LONG>(kSize), static_cast<LONG>(kSize)};
    const FLOAT green[4] = {0, 1, 0, 1};

    auto record = [&](void* list, void* readback, D3D12_RESOURCE_STATES target_state) {
        if (target_state != D3D12_RESOURCE_STATE_RENDER_TARGET) {
            D3D12_RESOURCE_BARRIER back{};
            back.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            back.Transition.pResource = static_cast<ID3D12Resource*>(target);
            back.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            back.Transition.StateBefore = target_state;
            back.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
            slot<BarrierFn>(list, kListResourceBarrier)(list, 1, &back);
        }
        slot<SetObjectFn>(list, kListSetGraphicsRootSignature)(list, root);
        slot<SetObjectFn>(list, kListSetPipelineState)(list, pipeline);
        slot<SetTargetsFn>(list, kListOMSetRenderTargets)(list, 1, &rtv, FALSE, nullptr);
        slot<ViewportsFn>(list, kListRSSetViewports)(list, 1, &viewport);
        slot<ScissorsFn>(list, kListRSSetScissorRects)(list, 1, &scissor);
        slot<ClearFn>(list, kListClearRenderTargetView)(list, rtv, green, 0, nullptr);
        slot<TopologyFn>(list, kListIASetPrimitiveTopology)(list, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        // Indexed: indices 0..2 select vertices 2, 0, 1 of the whole view (the left triangle).
        slot<SetVbFn>(list, kListIASetVertexBuffers)(list, 0, 1, &whole);
        slot<SetIbFn>(list, kListIASetIndexBuffer)(list, &ibv);
        slot<DrawIndexedFn>(list, kListDrawIndexedInstanced)(list, 3, 1, 0, 0, 0);
        // Non-indexed from the view that starts inside the same memory (the right triangle).
        slot<SetVbFn>(list, kListIASetVertexBuffers)(list, 0, 1, &tail);
        slot<DrawFn>(list, kListDrawInstanced)(list, 3, 1, 0, 0);
        D3D12_RESOURCE_BARRIER to_copy{};
        to_copy.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        to_copy.Transition.pResource = static_cast<ID3D12Resource*>(target);
        to_copy.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        to_copy.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
        to_copy.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
        slot<BarrierFn>(list, kListResourceBarrier)(list, 1, &to_copy);
        D3D12_TEXTURE_COPY_LOCATION dst{};
        dst.pResource = static_cast<ID3D12Resource*>(readback);
        dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dst.PlacedFootprint.Footprint = {DXGI_FORMAT_R8G8B8A8_UNORM, kSize, kSize, 1, kRowPitch};
        D3D12_TEXTURE_COPY_LOCATION src{};
        src.pResource = static_cast<ID3D12Resource*>(target);
        src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        slot<CopyTextureFn>(list, kListCopyTextureRegion)(list, &dst, 0, 0, 0, &src, nullptr);
        CHECK(slot<CloseFn>(list, kListClose)(list) == S_OK, "list Close");
    };
    UINT64 fence_value = 0;
    auto submit = [&](void* list) {
        void* one[] = {list};
        slot<ExecuteFn>(queue, kQueueExecuteCommandLists)(queue, 1, one);
        ++fence_value;
        CHECK(slot<QueueSignalFn>(queue, kQueueSignal)(queue, fence, fence_value) == S_OK, "queue Signal");
        HANDLE done = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        CHECK(slot<FenceEventFn>(fence, kFenceSetEventOnCompletion)(fence, fence_value, done) == S_OK, "fence event");
        CHECK(WaitForSingleObject(done, 10000) == WAIT_OBJECT_0, "GPU work completes");
        CloseHandle(done);
    };
    auto map = [&](void* readback) -> const uint8_t* {
        void* result = nullptr;
        const HRESULT map_hr = slot<MapFn>(readback, kResMap)(readback, 0, nullptr, &result);
        CHECK(map_hr == S_OK && result, "readback Map hr=0x%08lx", static_cast<unsigned long>(map_hr));
        return static_cast<const uint8_t*>(result);
    };
    const float R[4] = {1, 0, 0, 1}, B[4] = {0, 0, 1, 1}, W[4] = {1, 1, 1, 1}, Y[4] = {1, 1, 0, 1};
    auto v = [](float x, float y, const float* c) { return Vertex{x, y, c[0], c[1], c[2], c[3]}; };

    // --- First submission: the data is written after the draws were recorded. ---------------
    std::memset(vertex_memory, 0, kVertexBytes);
    std::memset(index_memory, 0, kIndexBytes);
    record(lists[0], readbacks[0], D3D12_RESOURCE_STATE_RENDER_TARGET);
    // Left half: a red triangle over the top-left quadrant's lower-left half.
    vertex_memory[0] = v(-1, 1, R);
    vertex_memory[1] = v(-1, 0, R);
    vertex_memory[2] = v(0, 0, R);
    index_memory[0] = 2;
    index_memory[1] = 0;
    index_memory[2] = 1;
    // Right half, through the tail view (its vertex 0 is vertex 8 of the memory): blue.
    vertex_memory[8] = v(0, 1, B);
    vertex_memory[9] = v(1, 1, B);
    vertex_memory[10] = v(1, 0, B);
    submit(lists[0]);
    g_pixels = map(readbacks[0]);
    if (!g_pixels) return 1;
    const unsigned half = kSize / 2;
    CHECK(clear_pixels(0, half) == half * half && clear_pixels(half, half) == half * half,
          "control: the bottom half keeps the clear colour (%u and %u of %u)", clear_pixels(0, half), clear_pixels(half, half),
          half * half);
    Pixel p = at(8, half - 16);   // near (-0.875, 0.25): inside the left triangle
    CHECK(p.r > 215 && p.g < 40 && p.b < 40,
          "indexed draw from plain title memory, written after recording, is red inside its triangle: (%d, %d, %d)", p.r, p.g, p.b);
    p = at(half - 8, 8);   // near (-0.125, 0.875): outside the left triangle
    CHECK(is_clear(p), "and leaves the rest of its quadrant alone: (%d, %d, %d)", p.r, p.g, p.b);
    p = at(kSize - 16, 8);   // near (0.75, 0.875): inside the right triangle
    CHECK(p.r < 40 && p.g < 40 && p.b > 215,
          "non-indexed draw through a view that starts inside the same memory is blue: (%d, %d, %d)", p.r, p.g, p.b);

    // --- Second submission: the same bindings after the data changed. -----------------------
    vertex_memory[0] = v(-1, 1, W);
    vertex_memory[1] = v(0, 1, W);
    vertex_memory[2] = v(0, 0, W);   // now the upper-right half of the top-left quadrant, white
    vertex_memory[8] = v(0, 0, Y);
    vertex_memory[9] = v(1, 0, Y);
    vertex_memory[10] = v(0, 1, Y);  // now the lower-left half of the top-right quadrant, yellow
    record(lists[1], readbacks[1], D3D12_RESOURCE_STATE_COPY_SOURCE);
    submit(lists[1]);
    g_pixels = map(readbacks[1]);
    if (!g_pixels) return 1;
    p = at(half - 8, 8);
    CHECK(p.r > 215 && p.g > 215 && p.b > 215, "second submission draws the changed vertices (white): (%d, %d, %d)", p.r, p.g, p.b);
    p = at(8, half - 16);
    CHECK(is_clear(p), "and no longer the first triangle: (%d, %d, %d)", p.r, p.g, p.b);
    p = at(half + 8, half - 8);   // near (0.125, 0.125): inside the new right triangle
    CHECK(p.r > 215 && p.g > 215 && p.b < 40, "changed tail-view vertices are drawn (yellow): (%d, %d, %d)", p.r, p.g, p.b);

    const std::string after = read_log();
    if (!after.empty()) {
        CHECK(count_of(after, "title memory without a host buffer") == stubs_before,
              "no binding is logged as unimplemented (%zu new)", count_of(after, "title memory without a host buffer") - stubs_before);
        CHECK(count_of(after, "host buffer for bound title memory") > count_of(before, "host buffer for bound title memory"),
              "the host buffers made for bound title memory are logged");
    } else {
        std::printf("note: no BX_LOG_FILE; the log checks did not run\n");
    }

    VirtualFree(vertex_memory, 0, MEM_RELEASE);
    VirtualFree(index_memory, 0, MEM_RELEASE);
    for (void* object : {rtv_heap, readbacks[1], readbacks[0], target, pipeline, root, fence, lists[1], lists[0], allocators[1],
                         allocators[0], queue, dev}) {
        slot<ReleaseFn>(object, kRelease)(object);
    }
    std::printf("%s: test_d3d12_title_memory_geometry (%d of %d checks passed)\n", g_failed ? "FAIL" : "PASS", g_checks - g_failed, g_checks);
    return g_failed ? 1 : 0;
}
