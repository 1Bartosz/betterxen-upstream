/*
 * Conformance test: a translated console pipeline binds the input layout's elements to the vertex
 * shader's inputs by semantic name and index, not by their order in the layout.
 *
 * Direct3D 12 links an input element to the vertex-shader input with the same semantic; the order
 * of the elements in D3D12_INPUT_LAYOUT_DESC does not matter (public D3D12 documentation, input
 * layouts and shader signatures). A console vertex shader finds input register r in v[4 + 4r]
 * (docs/research/console-shader-abi.md), and its container's input signature (ISG1) gives each
 * register its semantic.
 *
 * Here the input signature is POSITION0 (register 0), TEXCOORD0 (1), COLOR0 (2), and the layout
 * lists POSITION (R32G32B32_FLOAT at 0), COLOR (R8G8B8A8_UNORM at 12), TEXCOORD (R32G32_FLOAT at
 * 16): the same three semantics in another order. Every vertex has TEXCOORD (0.25, 0.5) and COLOR
 * (255, 0, 0, 255). The vertex shader (GFX10.3 assembly of our own, assembled with the public LLVM
 * assembler, gfx1030):
 *     s_swappc_b64 s[4:5], s[4:5]       ; the console vertex-fetch call
 *     v_mov_b32 v2, 0
 *     v_mov_b32 v3, 1.0
 *     exp pos0, v4, v5, v2, v3 done     ; position = (POSITION .xy, 0, 1)
 *     exp param0, v8, v9, v12, v3       ; parameter 0 = (TEXCOORD .x, TEXCOORD .y, COLOR .r, 1)
 *     s_endpgm
 * and the pixel shader of test_d3d12_console_pipeline_first_draw exports parameter 0 .xyz with
 * alpha 1. Bound by semantic, a full-target quad is (64, 128, 255). Bound by layout order it would
 * be (255, 0, 64): COLOR in register 1, TEXCOORD in register 2. The expectation is from the program
 * and the vertex data, not from the translator.
 *
 * Slots (Xbox-layout tables, ADR 0009): as test_d3d12_console_root_constants, without
 * SetGraphicsRoot32BitConstant.
 */
#include <windows.h>
#include <d3d12.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

extern "C" __declspec(dllimport) HRESULT WINAPI D3D12XboxCreateDevice(PVOID adapter, const void* params, REFIID riid,
                                                                      void** ppv);

namespace {

constexpr int kRelease = 2;
constexpr int kDevCreateCommandAllocator = 9, kDevCreateDescriptorHeap = 14, kDevCreateRootSignature = 16;
constexpr int kDevCreateRenderTargetView = 20, kDevCreateCommittedResource = 27, kDevCreateFence = 36;
constexpr int kDevCreateCommandQueueX = 48, kDevCreateCommandListX = 73, kDevCreatePipelineState = 86;
constexpr int kResMap = 8, kResGetGpuVirtualAddress = 11, kHeapGetCpuStart = 9;
constexpr int kListClose = 9, kListDrawInstanced = 12, kListCopyTextureRegion = 16;
constexpr int kListIASetPrimitiveTopology = 20, kListRSSetViewports = 21, kListRSSetScissorRects = 22;
constexpr int kListSetPipelineState = 25, kListResourceBarrier = 26, kListSetGraphicsRootSignature = 34;
constexpr int kListIASetVertexBuffers = 48, kListOMSetRenderTargets = 50, kListClearRenderTargetView = 52;
constexpr int kQueueExecuteCommandLists = 10, kQueueSignal = 16, kFenceSetEventOnCompletion = 9;

constexpr UINT kSize = 64;
constexpr UINT kRowPitch = 256;

const uint32_t kVs[] = {0xbe842104, 0x7e040280, 0x7e0602f2, 0xf80008cf, 0x03020504, 0xf800020f, 0x030c0908, 0xbf810000};
const uint32_t kPs[] = {0xbefc0302, 0xc8080000, 0xc8090001, 0xc80c0100, 0xc80d0101, 0xc8100200,
                        0xc8110201, 0x7e0a02f2, 0xf800180f, 0x05040302, 0xbf810000};

int g_checks = 0;
int g_failed = 0;

#define CHECK(cond, ...)                                                                          \
    do {                                                                                          \
        ++g_checks;                                                                               \
        if (!(cond)) {                                                                            \
            ++g_failed;                                                                           \
            std::fprintf(stderr, "FAIL: test_d3d12_console_input_semantics:%d: ", __LINE__);       \
            std::fprintf(stderr, __VA_ARGS__);                                                    \
            std::fprintf(stderr, "\n");                                                           \
        }                                                                                         \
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
using CreateStreamFn = HRESULT(STDMETHODCALLTYPE*)(void*, const D3D12_PIPELINE_STATE_STREAM_DESC*, REFIID, void**);
using MapFn = HRESULT(STDMETHODCALLTYPE*)(void*, UINT, const D3D12_RANGE*, void**);
using GetGpuVaFn = D3D12_GPU_VIRTUAL_ADDRESS(STDMETHODCALLTYPE*)(void*);
using CloseFn = HRESULT(STDMETHODCALLTYPE*)(void*);
using DrawFn = void(STDMETHODCALLTYPE*)(void*, UINT, UINT, UINT, UINT);
using CopyTextureFn = void(STDMETHODCALLTYPE*)(void*, const D3D12_TEXTURE_COPY_LOCATION*, UINT, UINT, UINT,
                                               const D3D12_TEXTURE_COPY_LOCATION*, const D3D12_BOX*);
using TopologyFn = void(STDMETHODCALLTYPE*)(void*, D3D12_PRIMITIVE_TOPOLOGY);
using ViewportsFn = void(STDMETHODCALLTYPE*)(void*, UINT, const D3D12_VIEWPORT*);
using ScissorsFn = void(STDMETHODCALLTYPE*)(void*, UINT, const D3D12_RECT*);
using SetObjectFn = void(STDMETHODCALLTYPE*)(void*, void*);
using BarrierFn = UINT(STDMETHODCALLTYPE*)(void*, UINT, const D3D12_RESOURCE_BARRIER*);
using SetVbFn = void(STDMETHODCALLTYPE*)(void*, UINT, UINT, const D3D12_VERTEX_BUFFER_VIEW*);
using SetTargetsFn = void(STDMETHODCALLTYPE*)(void*, UINT, const D3D12_CPU_DESCRIPTOR_HANDLE*, BOOL,
                                              const D3D12_CPU_DESCRIPTOR_HANDLE*);
using ClearFn = void(STDMETHODCALLTYPE*)(void*, D3D12_CPU_DESCRIPTOR_HANDLE, const FLOAT*, UINT, const D3D12_RECT*);
using ExecuteFn = void(STDMETHODCALLTYPE*)(void*, UINT, void* const*);
using QueueSignalFn = HRESULT(STDMETHODCALLTYPE*)(void*, void*, UINT64);
using FenceEventFn = HRESULT(STDMETHODCALLTYPE*)(void*, UINT64, HANDLE);
using SerializeRootFn = HRESULT(WINAPI*)(const D3D12_VERSIONED_ROOT_SIGNATURE_DESC*, ID3DBlob**, ID3DBlob**);

void put32(std::vector<uint8_t>& out, size_t at, uint32_t value) { std::memcpy(out.data() + at, &value, 4); }
void put64(std::vector<uint8_t>& out, size_t at, uint64_t value) { std::memcpy(out.data() + at, &value, 8); }

uint32_t adler32(const std::vector<uint8_t>& data) {
    uint32_t a = 1, b = 0;
    for (uint8_t byte : data) {
        a = (a + byte) % 65521;
        b = (b + a) % 65521;
    }
    return (b << 16) | a;
}

/* A console-style container of one stage's code (see the file comment). `fspx_stage` is the FSPX
 * stage number (1 pixel, 2 vertex). */
std::vector<uint8_t> console_container(const uint32_t* words, size_t count, uint32_t fspx_stage) {
    // The stage code: one 12-byte header record, then the instructions.
    std::vector<uint8_t> code(12 + count * 4, 0);
    put32(code, 0, 0xD5800000u);
    std::memcpy(code.data() + 12, words, count * 4);
    // The FSSM block: filler in the stage slots, one stage record, the code.
    constexpr size_t kBase = 16, kRecord = 0x80, kCodeOffset = 0xA0;
    std::vector<uint8_t> fssm(kBase + kCodeOffset, 0);
    std::memcpy(fssm.data(), "FSSM", 4);
    for (size_t s = 0x18; s < 0x78; s += 8) put64(fssm, s, 0xDEADBEEFDEADBEEFull);
    put64(fssm, 0x30, kRecord);
    put64(fssm, kBase + kRecord, kCodeOffset);
    put64(fssm, kBase + kRecord + 8, code.size());
    fssm.insert(fssm.end(), code.begin(), code.end());
    // A zlib stream with one stored block.
    std::vector<uint8_t> zlib = {0x78, 0x01, 0x01};
    const uint16_t len = static_cast<uint16_t>(fssm.size());
    const uint16_t nlen = static_cast<uint16_t>(~len);
    zlib.insert(zlib.end(), {static_cast<uint8_t>(len), static_cast<uint8_t>(len >> 8), static_cast<uint8_t>(nlen),
                             static_cast<uint8_t>(nlen >> 8)});
    zlib.insert(zlib.end(), fssm.begin(), fssm.end());
    const uint32_t sum = adler32(fssm);
    zlib.insert(zlib.end(), {static_cast<uint8_t>(sum >> 24), static_cast<uint8_t>(sum >> 16), static_cast<uint8_t>(sum >> 8),
                             static_cast<uint8_t>(sum)});
    // The ACCC chunk: the FSPX table (stage configuration only), then the XBCH record.
    std::vector<uint8_t> chunk(40 + 24, 0);
    std::memcpy(chunk.data(), "FSPX", 4);
    put32(chunk, 4, 1);    // version
    put32(chunk, 8, 1);    // section count
    put32(chunk, 16, 1);   // section id 1: stage configuration
    put32(chunk, 20, 28);  // offset
    put32(chunk, 24, 12);  // size
    put32(chunk, 28, fspx_stage);
    put32(chunk, 32, 6);   // shader model 6.0
    std::memcpy(chunk.data() + 40, "XBCH", 4);
    put32(chunk, 44, 1);
    put64(chunk, 48, zlib.size());
    put64(chunk, 56, fssm.size());
    chunk.insert(chunk.end(), zlib.begin(), zlib.end());
    while (chunk.size() % 4) chunk.push_back(0);
    const uint32_t total = 32 + 4 + 8 + static_cast<uint32_t>(chunk.size());
    std::vector<uint8_t> out(total, 0);
    std::memcpy(out.data(), "DXBC", 4);
    put32(out, 20, 1);
    put32(out, 24, total);
    put32(out, 28, 1);    // one chunk
    put32(out, 32, 36);   // at offset 36
    std::memcpy(out.data() + 36, "ACCC", 4);
    put32(out, 40, static_cast<uint32_t>(chunk.size()));
    std::memcpy(out.data() + 44, chunk.data(), chunk.size());
    return out;
}

/* An input-signature chunk (ISG1): one element per semantic, register = position in `names`. */
std::vector<uint8_t> isg1(const std::vector<const char*>& names) {
    const size_t elements = 8 + names.size() * 32;
    std::vector<uint8_t> data(elements, 0);
    put32(data, 0, static_cast<uint32_t>(names.size()));
    put32(data, 4, 8);
    for (size_t i = 0; i < names.size(); ++i) {
        const size_t e = 8 + i * 32;
        put32(data, e + 4, static_cast<uint32_t>(data.size()));   // name offset, from the chunk data
        put32(data, e + 16, 3);                                    // component type: float
        put32(data, e + 20, static_cast<uint32_t>(i));             // register
        data[e + 24] = 0xf;                                        // mask
        data[e + 25] = 0xf;
        const size_t len = std::strlen(names[i]) + 1;
        data.insert(data.end(), names[i], names[i] + len);
    }
    while (data.size() % 4) data.push_back(0);
    return data;
}

/* `container` with one more chunk, `tag` holding `data`, after its others. */
std::vector<uint8_t> with_chunk(const std::vector<uint8_t>& container, const char* tag, const std::vector<uint8_t>& data) {
    uint32_t count = 0;
    std::memcpy(&count, container.data() + 28, 4);
    // Header (32 bytes), the offsets, then the chunks; one more offset shifts every chunk by 4.
    std::vector<uint8_t> out(container.begin(), container.begin() + 32);
    out.resize(32 + 4 * (count + 1), 0);
    for (uint32_t c = 0; c < count; ++c) {
        uint32_t at = 0;
        std::memcpy(&at, container.data() + 32 + 4 * c, 4);
        put32(out, 32 + 4 * c, at + 4);
    }
    out.insert(out.end(), container.begin() + 32 + 4 * count, container.end());
    put32(out, 32 + 4 * count, static_cast<uint32_t>(out.size()));
    out.insert(out.end(), tag, tag + 4);
    std::vector<uint8_t> size(4);
    put32(size, 0, static_cast<uint32_t>(data.size()));
    out.insert(out.end(), size.begin(), size.end());
    out.insert(out.end(), data.begin(), data.end());
    put32(out, 24, static_cast<uint32_t>(out.size()));
    put32(out, 28, count + 1);
    return out;
}

/* A pipeline-state stream: subobjects are pointer-aligned { type, payload } pairs. */
struct Stream {
    std::vector<uint8_t> bytes;
    template <typename T>
    void add(D3D12_PIPELINE_STATE_SUBOBJECT_TYPE type, const T& payload) {
        struct alignas(void*) Subobject {
            D3D12_PIPELINE_STATE_SUBOBJECT_TYPE type;
            T payload;
        };
        Subobject s{};
        s.type = type;
        s.payload = payload;
        const auto* raw = reinterpret_cast<const uint8_t*>(&s);
        bytes.insert(bytes.end(), raw, raw + sizeof(s));
    }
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

} // namespace

int main() {
    char temp[MAX_PATH] = {};
    char cache[MAX_PATH + 64] = {};
    GetTempPathA(sizeof(temp), temp);
    std::snprintf(cache, sizeof(cache), "%sbx-shader-cache-%lu-%lu", temp, static_cast<unsigned long>(GetCurrentProcessId()),
                  static_cast<unsigned long>(GetTickCount()));
    SetEnvironmentVariableA("BX_CONSOLE_SHADERS", "1");
    SetEnvironmentVariableA("BX_SHADER_CACHE", cache);
    const std::string before = read_log();

    alignas(8) unsigned char title_params[80] = {};
    const UINT version = 0x20004;   // a non-zero version selects the Xbox-layout device
    std::memcpy(title_params, &version, sizeof(version));
    void* dev = nullptr;
    HRESULT hr = D3D12XboxCreateDevice(nullptr, title_params, __uuidof(ID3D12Device), &dev);
    if (hr == E_NOINTERFACE) {
        std::printf("SKIP: test_d3d12_console_input_semantics: host lacks the Xbox-layout device interface (E_NOINTERFACE)\n");
        return 77;
    }
    CHECK(hr == S_OK && dev != nullptr, "Xbox-layout device creation hr=0x%08lx", static_cast<unsigned long>(hr));
    if (!dev) return 1;
    HMODULE d3d12 = LoadLibraryA("d3d12.dll");
    auto serialize = d3d12 ? reinterpret_cast<SerializeRootFn>(
                                 reinterpret_cast<void*>(GetProcAddress(d3d12, "D3D12SerializeVersionedRootSignature")))
                           : nullptr;
    HMODULE dxc = LoadLibraryA("dxcompiler.dll");
    if (!serialize || !dxc) {
        std::printf("SKIP: test_d3d12_console_input_semantics: %s\n",
                    dxc ? "no root-signature serializer in this bottle"
                        : "no dxcompiler.dll beside the shims (run with bx-cli run --gdk-libraries)");
        return 77;
    }

    const QueueDescX qdesc{D3D12_COMMAND_LIST_TYPE_DIRECT, 0, 0, 0};
    const ListDescX ldesc{D3D12_COMMAND_LIST_TYPE_DIRECT, 0, 0, 0};
    void* queue = nullptr;
    void* allocator = nullptr;
    void* list = nullptr;
    void* fence = nullptr;
    slot<CreateQueueXFn>(dev, kDevCreateCommandQueueX)(dev, &qdesc, __uuidof(ID3D12CommandQueue), &queue);
    slot<CreateAllocatorFn>(dev, kDevCreateCommandAllocator)(dev, D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator),
                                                             &allocator);
    slot<CreateListXFn>(dev, kDevCreateCommandListX)(dev, &ldesc, allocator, nullptr, __uuidof(ID3D12GraphicsCommandList), &list);
    slot<CreateFenceFn>(dev, kDevCreateFence)(dev, 0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), &fence);

    D3D12_VERSIONED_ROOT_SIGNATURE_DESC root_desc{};
    root_desc.Version = D3D_ROOT_SIGNATURE_VERSION_1_0;
    root_desc.Desc_1_0.NumParameters = 0;
    root_desc.Desc_1_0.pParameters = nullptr;
    root_desc.Desc_1_0.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
    ID3DBlob* root_blob = nullptr;
    hr = serialize(&root_desc, &root_blob, nullptr);
    void* root = nullptr;
    if (SUCCEEDED(hr) && root_blob) {
        hr = slot<CreateRootFn>(dev, kDevCreateRootSignature)(dev, 0, root_blob->GetBufferPointer(), root_blob->GetBufferSize(),
                                                              __uuidof(ID3D12RootSignature), &root);
    }
    CHECK(hr == S_OK && root, "CreateRootSignature(no parameters) hr=0x%08lx", static_cast<unsigned long>(hr));

    const std::vector<uint8_t> vs = with_chunk(console_container(kVs, sizeof(kVs) / 4, 2), "ISG1", isg1({"POSITION", "TEXCOORD", "COLOR"}));
    const std::vector<uint8_t> ps = console_container(kPs, sizeof(kPs) / 4, 1);
    const D3D12_INPUT_ELEMENT_DESC elements[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 16, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
    };
    void* pipeline = nullptr;
    {
        Stream s;
        s.add(D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_ROOT_SIGNATURE, static_cast<ID3D12RootSignature*>(root));
        s.add(D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_VS, D3D12_SHADER_BYTECODE{vs.data(), vs.size()});
        s.add(D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PS, D3D12_SHADER_BYTECODE{ps.data(), ps.size()});
        s.add(D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_INPUT_LAYOUT, D3D12_INPUT_LAYOUT_DESC{elements, 3});
        s.add(D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PRIMITIVE_TOPOLOGY, D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE);
        D3D12_RT_FORMAT_ARRAY formats{};
        formats.NumRenderTargets = 1;
        formats.RTFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
        s.add(D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RENDER_TARGET_FORMATS, formats);
        D3D12_RASTERIZER_DESC raster{};
        raster.FillMode = D3D12_FILL_MODE_SOLID;
        raster.CullMode = D3D12_CULL_MODE_NONE;
        raster.DepthClipEnable = TRUE;
        s.add(D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RASTERIZER, raster);
        s.add(D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL, D3D12_DEPTH_STENCIL_DESC{});
        s.add(D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_SAMPLE_DESC, DXGI_SAMPLE_DESC{1, 0});
        const D3D12_PIPELINE_STATE_STREAM_DESC desc{s.bytes.size(), s.bytes.data()};
        hr = slot<CreateStreamFn>(dev, kDevCreatePipelineState)(dev, &desc, __uuidof(ID3D12PipelineState), &pipeline);
    }
    CHECK(hr == S_OK && pipeline, "CreatePipelineState(console pair with three inputs) hr=0x%08lx", static_cast<unsigned long>(hr));

    D3D12_HEAP_PROPERTIES default_heap{}, upload_heap{}, readback_heap{};
    default_heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    upload_heap.Type = D3D12_HEAP_TYPE_UPLOAD;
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
    buffer_desc.Height = 1;
    buffer_desc.DepthOrArraySize = 1;
    buffer_desc.MipLevels = 1;
    buffer_desc.SampleDesc.Count = 1;
    buffer_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    auto committed = slot<CreateCommittedFn>(dev, kDevCreateCommittedResource);
    void* target = nullptr;
    void* readback = nullptr;
    void* vertices = nullptr;
    hr = committed(dev, &default_heap, D3D12_HEAP_FLAG_NONE, &target_desc, D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr,
                   __uuidof(ID3D12Resource), &target);
    CHECK(hr == S_OK && target, "render target hr=0x%08lx", static_cast<unsigned long>(hr));
    buffer_desc.Width = static_cast<UINT64>(kRowPitch) * kSize;
    hr = committed(dev, &readback_heap, D3D12_HEAP_FLAG_NONE, &buffer_desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                   __uuidof(ID3D12Resource), &readback);
    CHECK(hr == S_OK && readback, "readback buffer hr=0x%08lx", static_cast<unsigned long>(hr));
    buffer_desc.Width = 4096;
    hr = committed(dev, &upload_heap, D3D12_HEAP_FLAG_NONE, &buffer_desc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                   __uuidof(ID3D12Resource), &vertices);
    CHECK(hr == S_OK && vertices, "vertex buffer hr=0x%08lx", static_cast<unsigned long>(hr));
    D3D12_DESCRIPTOR_HEAP_DESC heap_desc{};
    heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    heap_desc.NumDescriptors = 1;
    void* rtv_heap = nullptr;
    hr = slot<CreateHeapFn>(dev, kDevCreateDescriptorHeap)(dev, &heap_desc, __uuidof(ID3D12DescriptorHeap), &rtv_heap);
    CHECK(hr == S_OK && rtv_heap, "RTV heap hr=0x%08lx", static_cast<unsigned long>(hr));
    if (!queue || !allocator || !list || !fence || !root || !pipeline || !target || !readback || !vertices || !rtv_heap) {
        std::fprintf(stderr, "FAIL: test_d3d12_console_input_semantics: setup\n");
        return 1;
    }
    const D3D12_CPU_DESCRIPTOR_HANDLE rtv = slot<HeapStartFn>(rtv_heap, kHeapGetCpuStart)(rtv_heap);
    slot<CreateRtvFn>(dev, kDevCreateRenderTargetView)(dev, target, nullptr, rtv);

    struct Vertex {
        float x, y, z;
        uint8_t color[4];
        float u, v;
    };
    static_assert(sizeof(Vertex) == 24, "vertex layout");
    const float corners[6][2] = {{-1, 1}, {1, 1}, {-1, -1}, {-1, -1}, {1, 1}, {1, -1}};
    Vertex quad[6];
    for (int i = 0; i < 6; ++i) quad[i] = {corners[i][0], corners[i][1], 0.0f, {255, 0, 0, 255}, 0.25f, 0.5f};
    void* mapped = nullptr;
    hr = slot<MapFn>(vertices, kResMap)(vertices, 0, nullptr, &mapped);
    CHECK(hr == S_OK && mapped, "vertex buffer Map hr=0x%08lx", static_cast<unsigned long>(hr));
    if (!mapped) return 1;
    std::memcpy(mapped, quad, sizeof(quad));
    const D3D12_VERTEX_BUFFER_VIEW vbv{slot<GetGpuVaFn>(vertices, kResGetGpuVirtualAddress)(vertices), sizeof(quad), sizeof(Vertex)};

    const D3D12_VIEWPORT viewport{0, 0, static_cast<float>(kSize), static_cast<float>(kSize), 0, 1};
    const D3D12_RECT scissor{0, 0, static_cast<LONG>(kSize), static_cast<LONG>(kSize)};
    const FLOAT green[4] = {0, 1, 0, 1};
    slot<SetObjectFn>(list, kListSetGraphicsRootSignature)(list, root);
    slot<ViewportsFn>(list, kListRSSetViewports)(list, 1, &viewport);
    slot<ScissorsFn>(list, kListRSSetScissorRects)(list, 1, &scissor);
    slot<SetVbFn>(list, kListIASetVertexBuffers)(list, 0, 1, &vbv);
    slot<TopologyFn>(list, kListIASetPrimitiveTopology)(list, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    slot<SetTargetsFn>(list, kListOMSetRenderTargets)(list, 1, &rtv, FALSE, nullptr);
    slot<ClearFn>(list, kListClearRenderTargetView)(list, rtv, green, 0, nullptr);
    slot<SetObjectFn>(list, kListSetPipelineState)(list, pipeline);
    slot<DrawFn>(list, kListDrawInstanced)(list, 6, 1, 0, 0);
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

    void* lists[] = {list};
    slot<ExecuteFn>(queue, kQueueExecuteCommandLists)(queue, 1, lists);
    CHECK(slot<QueueSignalFn>(queue, kQueueSignal)(queue, fence, 1) == S_OK, "queue Signal");
    HANDLE done = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    CHECK(slot<FenceEventFn>(fence, kFenceSetEventOnCompletion)(fence, 1, done) == S_OK, "fence event");
    CHECK(WaitForSingleObject(done, 20000) == WAIT_OBJECT_0, "GPU work completes");
    CloseHandle(done);

    void* result = nullptr;
    hr = slot<MapFn>(readback, kResMap)(readback, 0, nullptr, &result);
    CHECK(hr == S_OK && result, "readback Map hr=0x%08lx", static_cast<unsigned long>(hr));
    if (!result) return 1;
    unsigned wrong = 0;
    for (UINT y = 1; y < kSize; y += 7) {
        for (UINT x = 1; x < kSize; x += 7) {
            const auto* p = static_cast<const uint8_t*>(result) + static_cast<size_t>(y) * kRowPitch + static_cast<size_t>(x) * 4;
            const bool ok = std::abs(p[0] - 64) <= 2 && std::abs(p[1] - 128) <= 2 && p[2] >= 253;
            if (!ok && wrong++ < 3) std::fprintf(stderr, "  pixel (%u, %u): %d %d %d, want 64 128 255\n", x, y, p[0], p[1], p[2]);
        }
    }
    CHECK(wrong == 0, "the draw shows TEXCOORD .xy and COLOR .r, bound by semantic: %u sampled pixel(s) differ", wrong);

    const std::string log = read_log();
    if (!log.empty()) {
        const std::string mine = log.substr(before.size() <= log.size() ? before.size() : 0);
        CHECK(count_of(mine, "is not drawn") == 0, "the pipeline is not refused (%zu)", count_of(mine, "is not drawn"));
    } else {
        std::printf("note: no BX_LOG_FILE; the log checks did not run\n");
    }

    for (void* object : {rtv_heap, vertices, readback, target, pipeline, root, fence, list, allocator, queue, dev}) {
        slot<ReleaseFn>(object, kRelease)(object);
    }
    std::printf("%s: test_d3d12_console_input_semantics (%d of %d checks passed)\n", g_failed ? "FAIL" : "PASS",
                g_checks - g_failed, g_checks);
    return g_failed ? 1 : 0;
}
