/*
 * Conformance test: a console vertex/pixel pipeline is translated when it is first drawn (#720).
 *
 * The pair is a program of our own in GFX10.3 assembly, assembled with the public LLVM assembler:
 *
 *   vertex:  s_swappc_b64 s[4:5], s[4:5]        ; the console vertex-fetch call: input element k
 *            v_mov_b32 v2, 0                    ;   arrives in v[4+4k : 7+4k]
 *            v_mov_b32 v3, 1.0
 *            exp pos0, v4, v5, v2, v3 done      ; position = (element 0 .xy, 0, 1)
 *            exp param0, v8, v9, v10, v3        ; parameter 0 = (element 1 .xyz, 1)
 *            s_endpgm
 *   pixel:   s_mov_b32 m0, s2
 *            v_interp_p1/p2 v2..v4, attr0.x/y/z ; the interpolated parameter 0
 *            v_mov_b32 v5, 1.0
 *            exp mrt0, v2, v3, v4, v5 done vm   ; colour = (parameter 0 .xyz, 1)
 *            s_endpgm
 *
 * So a quad whose left vertices carry red 0 and whose right vertices carry red 1, with green 0.5
 * and blue 0.25 everywhere, must come out as a horizontal red ramp: at pixel centre x of a
 * 128-pixel target, red = (x + 0.5) / 128. That expectation is from the program and the
 * rasterization rules, not from the translator.
 *
 * Each stage is wrapped in a container the shader gate refuses as console code (a DXBC file with
 * one ACCC chunk: a BetterXen FSPX v1 table, as in test_shader_gate) that also holds the console
 * code record the translator reads (XBCH: a zlib stream of an FSSM block; layout as documented
 * in shader-transpiler/crates/gfx10-translate/src/container.rs).
 *
 * Checked, through an Xbox-layout device with BX_CONSOLE_SHADERS=1:
 *   1. CreatePipelineState succeeds for the console pair (without translation it is E_NOTIMPL);
 *   2. the draw produces the ramp;
 *   3. the same pipeline drawn into a target of another format than it declared draws the same
 *      colours (one host pipeline per bound format);
 *   4. a second pipeline of the same pair takes its shaders from the disk cache;
 *   5. a pair the translator does not model (an image store) is created, draws nothing, and says
 *      why in the log;
 *   6. a descriptor the title copies itself reaches the draw. On the console a descriptor is 32
 *      bytes at its handle and titles copy them with memcpy. The test creates a constant-buffer
 *      view in heap slot 0, has Direct3D copy it to slot 4 (CopyDescriptorsSimple), copies slot
 *      4's 32 bytes to slot 2 by hand and binds slot 2 as the table: the two ways the target
 *      build moves a descriptor, one after the other. The vertex shader (the `textured` case of gfx10-translate's golden files) reads
 *      four floats from entry 0 of root parameter 0's table and computes
 *      position = (c0 * x, c1 * y + c3, 0, 1), parameter 0 = (z, w, 0, 1). With c = (0.5, 0.5,
 *      0, 0) a full-target quad covers exactly the centre half, in the colour (z, w, 0).
 *   7. a root signature that is not made of tables reaches the translator (#715). The root
 *      signature is one root SRV. A console shader gets its 64-bit address in s8, s9, where a
 *      table pointer would take s8 alone, builds the buffer descriptor itself and reads element
 *      `vertex index` from it (docs/research/console-shader-abi.md). The vertex shader below does
 *      exactly that for its position and exports the colour (1, 0, 1). Two draws: positions in
 *      an upload buffer covering the left half, and positions in plain process memory (what a
 *      title's own allocation is to Direct3D) covering the top-right quarter.
 *
 * Slots (Xbox-layout tables, ADR 0009): 2 Release; device 9 CreateCommandAllocator,
 * 14 CreateDescriptorHeap, 16 CreateRootSignature, 17 CreateConstantBufferView, 20 CreateRenderTargetView,
 * 24 CopyDescriptorsSimple,
 * 27 CreateCommittedResource, 36 CreateFence, 48 CreateCommandQueueX, 73 CreateCommandListX,
 * 86 CreatePipelineState; resource 8 Map, 11 GetGPUVirtualAddress; descriptor heap 9
 * GetCPUDescriptorHandleForHeapStart; command list 9 Close, 12 DrawInstanced,
 * 16 CopyTextureRegion, 20 IASetPrimitiveTopology, 21 RSSetViewports, 22 RSSetScissorRects,
 * 25 SetPipelineState, 26 ResourceBarrier, 32 SetDescriptorHeaps, 34 SetGraphicsRootSignature,
 * 36 SetGraphicsRootDescriptorTable, 44 SetGraphicsRootShaderResourceView, 48 IASetVertexBuffers,
 * 50 OMSetRenderTargets, 52 ClearRenderTargetView; queue 10 ExecuteCommandLists, 16 Signal;
 * fence 9 SetEventOnCompletion.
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
constexpr int kDevCopyDescriptorsSimple = 24;
constexpr int kListSetGraphicsRootShaderResourceView = 44;
constexpr int kDevCreateConstantBufferView = 17, kListSetDescriptorHeaps = 32, kListSetGraphicsRootDescriptorTable = 36;

constexpr UINT kSize = 128;
constexpr UINT kRowPitch = kSize * 4;

const uint32_t kVs[] = {0xbe842104, 0x7e040280, 0x7e0602f2, 0xf80008cf, 0x03020504, 0xf800020f, 0x030a0908, 0xbf810000};
const uint32_t kPs[] = {0xbefc0302, 0xc8080000, 0xc8090001, 0xc80c0100, 0xc80d0101, 0xc8100200,
                        0xc8110201, 0x7e0a02f2, 0xf800180f, 0x05040302, 0xbf810000};
/* s_swappc_b64 s[4:5], s[4:5] ; s_load_dwordx4 s[12:15], s[8:9] ; s_buffer_load_dwordx4 s[16:19], s[12:15] ;
 * v_mul_f32 v0, s16, v4 ; v_fma_f32 v1, s17, v5, s19 ; v_mov_b32 v2, 0 ; v_mov_b32 v3, 1.0 ;
 * exp pos0, v0, v1, v2, v3 done ; exp param0, v6, v7, v2, v3 ; s_endpgm */
const uint32_t kTableVs[] = {0xbe842104, 0xf4080304, 0xfa000000, 0xbf8cc07f, 0xf4280406, 0xfa000000, 0xbf8cc07f, 0x10000810, 0xd54b0001,
                             0x004e0a11, 0x7e040280, 0x7e0602f2, 0xf80008cf, 0x03020100, 0xf800020f, 0x03020706, 0xbf810000};
/* s0 = s8 ; s1 = s9 | (16 << 16) ; s2 = -1 ; s3 = 0x11014fac        the root SRV's descriptor
 * buffer_load_dwordx4 v[0:3], v0, s[0:3], 0 idxen                   element v0: the vertex index
 * v4 = 1.0 ; v5 = 0 ; exp pos0, v0, v1, v2, v3 done ; exp param0, v4, v5, v4, v4 ; s_endpgm */
const uint32_t kPullVs[] = {0xbe800308, 0x8801ff09, 0x00100000, 0xbe8203c1, 0xbe8303ff, 0x11014fac, 0xe0382000, 0x80000000,
                            0x7e0802f2, 0x7e0a0280, 0xf80008cf, 0x03020100, 0xf800020f, 0x04040504, 0xbf810000};
/* image_store v0, v[1:2], s[20:27] dmask:0x1 dim:2D ; s_endpgm: no rule in the translator. */
const uint32_t kStorePs[] = {0xf0200108, 0x00050001, 0xbf810000};

int g_checks = 0;
int g_failed = 0;

#define CHECK(cond, ...)                                                                          \
    do {                                                                                          \
        ++g_checks;                                                                               \
        if (!(cond)) {                                                                            \
            ++g_failed;                                                                           \
            std::fprintf(stderr, "FAIL: test_d3d12_console_pipeline_first_draw:%d: ", __LINE__);  \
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
using CreateCbvFn = void(STDMETHODCALLTYPE*)(void*, const D3D12_CONSTANT_BUFFER_VIEW_DESC*, D3D12_CPU_DESCRIPTOR_HANDLE);
using CopySimpleFn = void(STDMETHODCALLTYPE*)(void*, UINT, D3D12_CPU_DESCRIPTOR_HANDLE, D3D12_CPU_DESCRIPTOR_HANDLE,
                                             D3D12_DESCRIPTOR_HEAP_TYPE);
using SetHeapsFn = void(STDMETHODCALLTYPE*)(void*, UINT, void* const*);
using SetRootVaFn = void(STDMETHODCALLTYPE*)(void*, UINT, D3D12_GPU_VIRTUAL_ADDRESS);
using SetTableFn = void(STDMETHODCALLTYPE*)(void*, UINT, D3D12_GPU_DESCRIPTOR_HANDLE);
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

struct Vertex {
    float x, y;
    float r, g, b;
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

/* Checks the ramp in a read-back image whose red channel is byte `red` of each pixel and blue
 * byte `blue`. Returns how many of the sampled pixels are wrong. */
unsigned wrong_pixels(const uint8_t* pixels, int red, int blue) {
    unsigned wrong = 0;
    for (UINT y = 3; y < kSize; y += 17) {
        for (UINT x = 0; x < kSize; x += 9) {
            const uint8_t* p = pixels + static_cast<size_t>(y) * kRowPitch + static_cast<size_t>(x) * 4;
            const int want_r = static_cast<int>((static_cast<float>(x) + 0.5f) / kSize * 255.0f + 0.5f);
            const bool ok = std::abs(p[red] - want_r) <= 3 && std::abs(p[1] - 128) <= 3 && std::abs(p[blue] - 64) <= 3;
            if (!ok) {
                if (wrong < 3) {
                    std::fprintf(stderr, "  pixel (%u, %u): r=%d g=%d b=%d, want %d 128 64\n", x, y, p[red], p[1], p[blue], want_r);
                }
                ++wrong;
            }
        }
    }
    return wrong;
}

} // namespace

int main() {
    // The translation path is opt-in and reads its switches when first used. A fresh cache folder
    // makes "compiled, then taken from the cache" hold on every run.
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
        std::printf("SKIP: test_d3d12_console_pipeline_first_draw: host lacks the Xbox-layout device interface (E_NOINTERFACE)\n");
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
        std::printf("SKIP: test_d3d12_console_pipeline_first_draw: %s\n",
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
    root_desc.Desc_1_0.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
    ID3DBlob* root_blob = nullptr;
    hr = serialize(&root_desc, &root_blob, nullptr);
    void* root = nullptr;
    if (SUCCEEDED(hr) && root_blob) {
        hr = slot<CreateRootFn>(dev, kDevCreateRootSignature)(dev, 0, root_blob->GetBufferPointer(), root_blob->GetBufferSize(),
                                                              __uuidof(ID3D12RootSignature), &root);
    }
    CHECK(hr == S_OK && root, "CreateRootSignature hr=0x%08lx", static_cast<unsigned long>(hr));

    // The pipelines: the title's semantic names are its own; the layout order is what counts.
    const std::vector<uint8_t> vs = console_container(kVs, sizeof(kVs) / 4, 2);
    const std::vector<uint8_t> ps = console_container(kPs, sizeof(kPs) / 4, 1);
    const std::vector<uint8_t> store_ps = console_container(kStorePs, sizeof(kStorePs) / 4, 1);
    const D3D12_INPUT_ELEMENT_DESC elements[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 8, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
    };
    auto make_pipeline = [&](const std::vector<uint8_t>& pixel, void** out) {
        Stream s;
        s.add(D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_ROOT_SIGNATURE, static_cast<ID3D12RootSignature*>(root));
        s.add(D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_VS, D3D12_SHADER_BYTECODE{vs.data(), vs.size()});
        s.add(D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PS, D3D12_SHADER_BYTECODE{pixel.data(), pixel.size()});
        s.add(D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_INPUT_LAYOUT, D3D12_INPUT_LAYOUT_DESC{elements, 2});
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
        return slot<CreateStreamFn>(dev, kDevCreatePipelineState)(dev, &desc, __uuidof(ID3D12PipelineState), out);
    };
    void* pipeline = nullptr;
    void* same_pair = nullptr;
    void* untranslatable = nullptr;
    hr = make_pipeline(ps, &pipeline);
    CHECK(hr == S_OK && pipeline, "CreatePipelineState(console pair) hr=0x%08lx", static_cast<unsigned long>(hr));
    hr = make_pipeline(ps, &same_pair);
    CHECK(hr == S_OK && same_pair, "CreatePipelineState(the same pair again) hr=0x%08lx", static_cast<unsigned long>(hr));
    hr = make_pipeline(store_ps, &untranslatable);
    CHECK(hr == S_OK && untranslatable, "CreatePipelineState(a pair that is not modelled) hr=0x%08lx", static_cast<unsigned long>(hr));

    // Case 6: a root signature with one descriptor table (the title's own range: one CBV), and
    // the pipeline whose vertex shader reads entry 0 of that table.
    D3D12_DESCRIPTOR_RANGE table_range{};
    table_range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_CBV;
    table_range.NumDescriptors = 1;
    D3D12_ROOT_PARAMETER table_param{};
    table_param.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    table_param.DescriptorTable = {1, &table_range};
    table_param.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    D3D12_VERSIONED_ROOT_SIGNATURE_DESC table_root_desc{};
    table_root_desc.Version = D3D_ROOT_SIGNATURE_VERSION_1_0;
    table_root_desc.Desc_1_0.NumParameters = 1;
    table_root_desc.Desc_1_0.pParameters = &table_param;
    table_root_desc.Desc_1_0.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
    ID3DBlob* table_root_blob = nullptr;
    hr = serialize(&table_root_desc, &table_root_blob, nullptr);
    void* table_root = nullptr;
    if (SUCCEEDED(hr) && table_root_blob) {
        hr = slot<CreateRootFn>(dev, kDevCreateRootSignature)(dev, 0, table_root_blob->GetBufferPointer(),
                                                              table_root_blob->GetBufferSize(), __uuidof(ID3D12RootSignature), &table_root);
    }
    CHECK(hr == S_OK && table_root, "CreateRootSignature(one table) hr=0x%08lx", static_cast<unsigned long>(hr));
    const std::vector<uint8_t> table_vs = console_container(kTableVs, sizeof(kTableVs) / 4, 2);
    const D3D12_INPUT_ELEMENT_DESC table_elements[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
    };
    void* table_pipeline = nullptr;
    {
        Stream s;
        s.add(D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_ROOT_SIGNATURE, static_cast<ID3D12RootSignature*>(table_root));
        s.add(D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_VS, D3D12_SHADER_BYTECODE{table_vs.data(), table_vs.size()});
        s.add(D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PS, D3D12_SHADER_BYTECODE{ps.data(), ps.size()});
        s.add(D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_INPUT_LAYOUT, D3D12_INPUT_LAYOUT_DESC{table_elements, 1});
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
        hr = slot<CreateStreamFn>(dev, kDevCreatePipelineState)(dev, &desc, __uuidof(ID3D12PipelineState), &table_pipeline);
    }
    CHECK(hr == S_OK && table_pipeline, "CreatePipelineState(console pair reading a table) hr=0x%08lx", static_cast<unsigned long>(hr));

    // Case 7: a root signature of one root SRV (t0), and the vertex-pulling pipeline. No input
    // layout: the shader fetches its own data.
    D3D12_ROOT_PARAMETER pull_param{};
    pull_param.ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
    pull_param.Descriptor = {0, 0};
    pull_param.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    D3D12_VERSIONED_ROOT_SIGNATURE_DESC pull_root_desc{};
    pull_root_desc.Version = D3D_ROOT_SIGNATURE_VERSION_1_0;
    pull_root_desc.Desc_1_0.NumParameters = 1;
    pull_root_desc.Desc_1_0.pParameters = &pull_param;
    ID3DBlob* pull_root_blob = nullptr;
    hr = serialize(&pull_root_desc, &pull_root_blob, nullptr);
    void* pull_root = nullptr;
    if (SUCCEEDED(hr) && pull_root_blob) {
        hr = slot<CreateRootFn>(dev, kDevCreateRootSignature)(dev, 0, pull_root_blob->GetBufferPointer(), pull_root_blob->GetBufferSize(),
                                                              __uuidof(ID3D12RootSignature), &pull_root);
    }
    CHECK(hr == S_OK && pull_root, "CreateRootSignature(one root SRV) hr=0x%08lx", static_cast<unsigned long>(hr));
    const std::vector<uint8_t> pull_vs = console_container(kPullVs, sizeof(kPullVs) / 4, 2);
    void* pull_pipeline = nullptr;
    {
        Stream s;
        s.add(D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_ROOT_SIGNATURE, static_cast<ID3D12RootSignature*>(pull_root));
        s.add(D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_VS, D3D12_SHADER_BYTECODE{pull_vs.data(), pull_vs.size()});
        s.add(D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PS, D3D12_SHADER_BYTECODE{ps.data(), ps.size()});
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
        hr = slot<CreateStreamFn>(dev, kDevCreatePipelineState)(dev, &desc, __uuidof(ID3D12PipelineState), &pull_pipeline);
    }
    CHECK(hr == S_OK && pull_pipeline, "CreatePipelineState(console pair with a root SRV) hr=0x%08lx", static_cast<unsigned long>(hr));

    // Two render targets of different formats, their views, readback buffers, the vertex buffer.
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
    target_desc.SampleDesc.Count = 1;
    target_desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    D3D12_RESOURCE_DESC buffer_desc{};
    buffer_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    buffer_desc.Height = 1;
    buffer_desc.DepthOrArraySize = 1;
    buffer_desc.MipLevels = 1;
    buffer_desc.SampleDesc.Count = 1;
    buffer_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    constexpr int kTargets = 4;   // 0, 1: the ramp in two formats; 2: the table case; 3: the root SRV case
    const DXGI_FORMAT target_formats[kTargets] = {DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM,
                                                  DXGI_FORMAT_R8G8B8A8_UNORM};
    void* targets[kTargets] = {};
    void* readbacks[kTargets] = {};
    void* vertices = nullptr;
    auto committed = slot<CreateCommittedFn>(dev, kDevCreateCommittedResource);
    for (int i = 0; i < kTargets; ++i) {
        target_desc.Format = target_formats[i];
        hr = committed(dev, &default_heap, D3D12_HEAP_FLAG_NONE, &target_desc, D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr,
                       __uuidof(ID3D12Resource), &targets[i]);
        CHECK(hr == S_OK && targets[i], "render target %d hr=0x%08lx", i, static_cast<unsigned long>(hr));
        buffer_desc.Width = static_cast<UINT64>(kRowPitch) * kSize;
        hr = committed(dev, &readback_heap, D3D12_HEAP_FLAG_NONE, &buffer_desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                       __uuidof(ID3D12Resource), &readbacks[i]);
        CHECK(hr == S_OK && readbacks[i], "readback buffer %d hr=0x%08lx", i, static_cast<unsigned long>(hr));
    }
    buffer_desc.Width = 64 * 1024;
    hr = committed(dev, &upload_heap, D3D12_HEAP_FLAG_NONE, &buffer_desc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                   __uuidof(ID3D12Resource), &vertices);
    CHECK(hr == S_OK && vertices, "vertex buffer hr=0x%08lx", static_cast<unsigned long>(hr));
    D3D12_DESCRIPTOR_HEAP_DESC heap_desc{};
    heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    heap_desc.NumDescriptors = kTargets;
    void* rtv_heap = nullptr;
    hr = slot<CreateHeapFn>(dev, kDevCreateDescriptorHeap)(dev, &heap_desc, __uuidof(ID3D12DescriptorHeap), &rtv_heap);
    CHECK(hr == S_OK && rtv_heap, "RTV heap hr=0x%08lx", static_cast<unsigned long>(hr));
    // The constant buffer and the shader-visible heap of case 6.
    void* constants = nullptr;
    buffer_desc.Width = 256;
    hr = committed(dev, &upload_heap, D3D12_HEAP_FLAG_NONE, &buffer_desc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                   __uuidof(ID3D12Resource), &constants);
    CHECK(hr == S_OK && constants, "constant buffer hr=0x%08lx", static_cast<unsigned long>(hr));
    D3D12_DESCRIPTOR_HEAP_DESC view_heap_desc{};
    view_heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    view_heap_desc.NumDescriptors = 16;
    view_heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    void* view_heap = nullptr;
    hr = slot<CreateHeapFn>(dev, kDevCreateDescriptorHeap)(dev, &view_heap_desc, __uuidof(ID3D12DescriptorHeap), &view_heap);
    CHECK(hr == S_OK && view_heap, "CBV/SRV heap hr=0x%08lx", static_cast<unsigned long>(hr));
    if (!queue || !allocator || !list || !fence || !root || !pipeline || !same_pair || !untranslatable || !targets[0] ||
        !targets[1] || !targets[2] || !targets[3] || !readbacks[0] || !readbacks[1] || !readbacks[2] || !readbacks[3] || !vertices ||
        !rtv_heap || !table_root || !table_pipeline || !constants || !view_heap || !pull_root || !pull_pipeline) {
        std::fprintf(stderr, "FAIL: test_d3d12_console_pipeline_first_draw: setup\n");
        return 1;
    }
    // Console descriptor handles are addresses; an RTV descriptor is 112 bytes there.
    D3D12_CPU_DESCRIPTOR_HANDLE rtvs[kTargets];
    rtvs[0] = slot<HeapStartFn>(rtv_heap, kHeapGetCpuStart)(rtv_heap);
    for (int i = 1; i < kTargets; ++i) rtvs[i].ptr = rtvs[0].ptr + 112 * static_cast<SIZE_T>(i);
    for (int i = 0; i < kTargets; ++i) slot<CreateRtvFn>(dev, kDevCreateRenderTargetView)(dev, targets[i], nullptr, rtvs[i]);

    // A quad over the whole target: red 0 on the left, 1 on the right; green 0.5, blue 0.25.
    const Vertex data[] = {
        {-1, 1, 0, 0.5f, 0.25f}, {1, 1, 1, 0.5f, 0.25f}, {-1, -1, 0, 0.5f, 0.25f},
        {-1, -1, 0, 0.5f, 0.25f}, {1, 1, 1, 0.5f, 0.25f}, {1, -1, 1, 0.5f, 0.25f},
    };
    void* mapped = nullptr;
    hr = slot<MapFn>(vertices, kResMap)(vertices, 0, nullptr, &mapped);
    CHECK(hr == S_OK && mapped, "vertex buffer Map hr=0x%08lx", static_cast<unsigned long>(hr));
    if (!mapped) return 1;
    std::memcpy(mapped, data, sizeof(data));
    const D3D12_VERTEX_BUFFER_VIEW vbv{slot<GetGpuVaFn>(vertices, kResGetGpuVirtualAddress)(vertices), sizeof(data), sizeof(Vertex)};

    // Case 6: a full-target quad of four-float vertices (x, y, z, w) with z = 1 and w = 0.5, at
    // offset 4096 of the same buffer; the constants (0.5, 0.5, 0, 0); the view in slot 0, and
    // the title's own copy of its 32 bytes into slot 2.
    const float quad[] = {-1, 1, 1, 0.5f, 1, 1, 1, 0.5f, -1, -1, 1, 0.5f, -1, -1, 1, 0.5f, 1, 1, 1, 0.5f, 1, -1, 1, 0.5f};
    std::memcpy(static_cast<uint8_t*>(mapped) + 4096, quad, sizeof(quad));
    const D3D12_VERTEX_BUFFER_VIEW table_vbv{vbv.BufferLocation + 4096, sizeof(quad), 16};
    void* constants_mapped = nullptr;
    hr = slot<MapFn>(constants, kResMap)(constants, 0, nullptr, &constants_mapped);
    CHECK(hr == S_OK && constants_mapped, "constant buffer Map hr=0x%08lx", static_cast<unsigned long>(hr));
    if (!constants_mapped) return 1;
    const float scale[4] = {0.5f, 0.5f, 0.0f, 0.0f};
    std::memset(constants_mapped, 0, 256);
    std::memcpy(constants_mapped, scale, sizeof(scale));
    const D3D12_CPU_DESCRIPTOR_HANDLE view_start = slot<HeapStartFn>(view_heap, kHeapGetCpuStart)(view_heap);
    const D3D12_CONSTANT_BUFFER_VIEW_DESC cbv{slot<GetGpuVaFn>(constants, kResGetGpuVirtualAddress)(constants), 256};
    slot<CreateCbvFn>(dev, kDevCreateConstantBufferView)(dev, &cbv, view_start);
    // Direct3D copies slot 0 to slot 4. Then the title's own copy: a console descriptor handle
    // is the address of its 32 bytes (the GPU handle is the same address), and the title copies
    // them without telling Direct3D.
    slot<CopySimpleFn>(dev, kDevCopyDescriptorsSimple)(dev, 1, {view_start.ptr + 4 * 32}, view_start,
                                                       D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    std::memcpy(reinterpret_cast<void*>(view_start.ptr + 2 * 32), reinterpret_cast<const void*>(view_start.ptr + 4 * 32), 32);
    const D3D12_GPU_DESCRIPTOR_HANDLE table{view_start.ptr + 2 * 32};

    // Case 7: positions for the left half at offset 8192 of the upload buffer, and positions for
    // the top-right quarter in plain memory of this process.
    const float left_half[] = {-1, 1, 0, 1, 0, 1, 0, 1, -1, -1, 0, 1, -1, -1, 0, 1, 0, 1, 0, 1, 0, -1, 0, 1};
    const float top_right[] = {0, 1, 0, 1, 1, 1, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 1, 1, 0, 1, 1, 0, 0, 1};
    std::memcpy(static_cast<uint8_t*>(mapped) + 8192, left_half, sizeof(left_half));
    const D3D12_GPU_VIRTUAL_ADDRESS left_half_va = vbv.BufferLocation + 8192;
    void* plain = VirtualAlloc(nullptr, 64 * 1024, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    CHECK(plain != nullptr, "VirtualAlloc for the plain-memory positions");
    if (!plain) return 1;
    std::memcpy(plain, top_right, sizeof(top_right));

    const D3D12_VIEWPORT viewport{0, 0, static_cast<float>(kSize), static_cast<float>(kSize), 0, 1};
    const D3D12_RECT scissor{0, 0, static_cast<LONG>(kSize), static_cast<LONG>(kSize)};
    const FLOAT green[4] = {0, 1, 0, 1};
    slot<SetObjectFn>(list, kListSetGraphicsRootSignature)(list, root);
    slot<ViewportsFn>(list, kListRSSetViewports)(list, 1, &viewport);
    slot<ScissorsFn>(list, kListRSSetScissorRects)(list, 1, &scissor);
    slot<SetVbFn>(list, kListIASetVertexBuffers)(list, 0, 1, &vbv);
    slot<TopologyFn>(list, kListIASetPrimitiveTopology)(list, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    // Target 0 (the declared format): the console pair draws the ramp, the same pair again
    // (its shaders now come from the cache), and the pair that is not modelled draws nothing.
    slot<SetTargetsFn>(list, kListOMSetRenderTargets)(list, 1, &rtvs[0], FALSE, nullptr);
    slot<ClearFn>(list, kListClearRenderTargetView)(list, rtvs[0], green, 0, nullptr);
    slot<SetObjectFn>(list, kListSetPipelineState)(list, pipeline);
    slot<DrawFn>(list, kListDrawInstanced)(list, 6, 1, 0, 0);
    slot<SetObjectFn>(list, kListSetPipelineState)(list, same_pair);
    slot<DrawFn>(list, kListDrawInstanced)(list, 6, 1, 0, 0);
    slot<SetObjectFn>(list, kListSetPipelineState)(list, untranslatable);
    slot<DrawFn>(list, kListDrawInstanced)(list, 6, 1, 0, 0);
    // Target 1 (another format than the pipeline declared): cleared, then the console pair.
    slot<SetTargetsFn>(list, kListOMSetRenderTargets)(list, 1, &rtvs[1], FALSE, nullptr);
    slot<ClearFn>(list, kListClearRenderTargetView)(list, rtvs[1], green, 0, nullptr);
    slot<SetObjectFn>(list, kListSetPipelineState)(list, pipeline);
    slot<DrawFn>(list, kListDrawInstanced)(list, 6, 1, 0, 0);

    // Target 2: the table case.
    void* heaps[] = {view_heap};
    slot<SetHeapsFn>(list, kListSetDescriptorHeaps)(list, 1, heaps);
    slot<SetObjectFn>(list, kListSetGraphicsRootSignature)(list, table_root);
    slot<SetTableFn>(list, kListSetGraphicsRootDescriptorTable)(list, 0, table);
    slot<SetTargetsFn>(list, kListOMSetRenderTargets)(list, 1, &rtvs[2], FALSE, nullptr);
    slot<ClearFn>(list, kListClearRenderTargetView)(list, rtvs[2], green, 0, nullptr);
    slot<SetVbFn>(list, kListIASetVertexBuffers)(list, 0, 1, &table_vbv);
    slot<SetObjectFn>(list, kListSetPipelineState)(list, table_pipeline);
    slot<DrawFn>(list, kListDrawInstanced)(list, 6, 1, 0, 0);

    // Target 3: the root SRV case. A root SRV address is the title's own address.
    slot<SetObjectFn>(list, kListSetGraphicsRootSignature)(list, pull_root);
    slot<SetTargetsFn>(list, kListOMSetRenderTargets)(list, 1, &rtvs[3], FALSE, nullptr);
    slot<ClearFn>(list, kListClearRenderTargetView)(list, rtvs[3], green, 0, nullptr);
    slot<SetObjectFn>(list, kListSetPipelineState)(list, pull_pipeline);
    slot<SetRootVaFn>(list, kListSetGraphicsRootShaderResourceView)(list, 0, left_half_va);
    slot<DrawFn>(list, kListDrawInstanced)(list, 6, 1, 0, 0);
    slot<SetRootVaFn>(list, kListSetGraphicsRootShaderResourceView)(list, 0, reinterpret_cast<D3D12_GPU_VIRTUAL_ADDRESS>(plain));
    slot<DrawFn>(list, kListDrawInstanced)(list, 6, 1, 0, 0);

    for (int i = 0; i < kTargets; ++i) {
        D3D12_RESOURCE_BARRIER to_copy{};
        to_copy.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        to_copy.Transition.pResource = static_cast<ID3D12Resource*>(targets[i]);
        to_copy.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        to_copy.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
        to_copy.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
        slot<BarrierFn>(list, kListResourceBarrier)(list, 1, &to_copy);
        D3D12_TEXTURE_COPY_LOCATION dst{};
        dst.pResource = static_cast<ID3D12Resource*>(readbacks[i]);
        dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dst.PlacedFootprint.Footprint = {target_formats[i], kSize, kSize, 1, kRowPitch};
        D3D12_TEXTURE_COPY_LOCATION src{};
        src.pResource = static_cast<ID3D12Resource*>(targets[i]);
        src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        slot<CopyTextureFn>(list, kListCopyTextureRegion)(list, &dst, 0, 0, 0, &src, nullptr);
    }
    CHECK(slot<CloseFn>(list, kListClose)(list) == S_OK, "list Close");

    void* lists[] = {list};
    slot<ExecuteFn>(queue, kQueueExecuteCommandLists)(queue, 1, lists);
    CHECK(slot<QueueSignalFn>(queue, kQueueSignal)(queue, fence, 1) == S_OK, "queue Signal");
    HANDLE done = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    CHECK(slot<FenceEventFn>(fence, kFenceSetEventOnCompletion)(fence, 1, done) == S_OK, "fence event");
    CHECK(WaitForSingleObject(done, 20000) == WAIT_OBJECT_0, "GPU work completes");
    CloseHandle(done);

    const int red_byte[2] = {0, 2}, blue_byte[2] = {2, 0};   // R8G8B8A8, then B8G8R8A8
    const char* names[2] = {"the declared format (R8G8B8A8)", "another format (B8G8R8A8)"};
    {
        // Case 7: magenta (255, 0, 255) in the left half and the top-right quarter, the clear
        // colour in the bottom-right quarter.
        void* result = nullptr;
        hr = slot<MapFn>(readbacks[3], kResMap)(readbacks[3], 0, nullptr, &result);
        CHECK(hr == S_OK && result, "readback 3 Map hr=0x%08lx", static_cast<unsigned long>(hr));
        if (!result) return 1;
        const auto* pixels = static_cast<const uint8_t*>(result);
        unsigned left_wrong = 0, plain_wrong = 0, rest_wrong = 0;
        for (UINT y = 2; y < kSize; y += 7) {
            for (UINT x = 2; x < kSize; x += 7) {
                const uint8_t* q = pixels + static_cast<size_t>(y) * kRowPitch + static_cast<size_t>(x) * 4;
                const bool magenta = q[0] > 250 && q[1] < 5 && q[2] > 250;
                const bool clear = q[0] < 5 && q[1] > 250 && q[2] < 5;
                if (x < 62) {
                    left_wrong += magenta ? 0 : 1;
                } else if (x >= 66 && y < 62) {
                    plain_wrong += magenta ? 0 : 1;
                } else if (x >= 66 && y >= 66) {
                    rest_wrong += clear ? 0 : 1;
                }
            }
        }
        CHECK(left_wrong == 0, "positions pulled from a root SRV in an upload buffer cover the left half: %u sampled pixel(s) differ",
              left_wrong);
        CHECK(plain_wrong == 0, "positions pulled from a root SRV in plain memory cover the top-right quarter: %u sampled pixel(s) differ",
              plain_wrong);
        CHECK(rest_wrong == 0, "nothing is drawn in the bottom-right quarter: %u sampled pixel(s) differ", rest_wrong);
    }
    for (int i = 0; i < 2; ++i) {   // the two ramp targets
        void* result = nullptr;
        hr = slot<MapFn>(readbacks[i], kResMap)(readbacks[i], 0, nullptr, &result);
        CHECK(hr == S_OK && result, "readback %d Map hr=0x%08lx", i, static_cast<unsigned long>(hr));
        if (!result) return 1;
        const unsigned wrong = wrong_pixels(static_cast<const uint8_t*>(result), red_byte[i], blue_byte[i]);
        CHECK(wrong == 0, "target of %s shows the red ramp: %u sampled pixel(s) differ", names[i], wrong);
    }
    {
        // Case 6: orange (255, 128, 0) inside the centre half, the clear colour outside it.
        void* result = nullptr;
        hr = slot<MapFn>(readbacks[2], kResMap)(readbacks[2], 0, nullptr, &result);
        CHECK(hr == S_OK && result, "readback 2 Map hr=0x%08lx", static_cast<unsigned long>(hr));
        if (!result) return 1;
        const auto* pixels = static_cast<const uint8_t*>(result);
        unsigned inside_wrong = 0, outside_wrong = 0;
        for (UINT y = 2; y < kSize; y += 7) {
            for (UINT x = 2; x < kSize; x += 7) {
                const uint8_t* q = pixels + static_cast<size_t>(y) * kRowPitch + static_cast<size_t>(x) * 4;
                const bool inside = x >= 34 && x < 94 && y >= 34 && y < 94;
                const bool outside = x < 30 || x >= 98 || y < 30 || y >= 98;
                if (inside && !(q[0] > 250 && std::abs(q[1] - 128) <= 3 && q[2] < 5)) ++inside_wrong;
                if (outside && !(q[0] < 5 && q[1] > 250 && q[2] < 5)) ++outside_wrong;
            }
        }
        CHECK(inside_wrong == 0, "the copied descriptor's constants scale the quad to the centre half: %u sampled pixel(s) inside are not orange",
              inside_wrong);
        CHECK(outside_wrong == 0, "nothing is drawn outside the centre half: %u sampled pixel(s) are not the clear colour", outside_wrong);
    }

    const std::string log = read_log();
    if (!log.empty()) {
        const std::string mine = log.substr(before.size() <= log.size() ? before.size() : 0);
        CHECK(count_of(mine, "kept for translation at first draw") == 5, "five pipelines are kept for translation (%zu)",
              count_of(mine, "kept for translation at first draw"));
        // Translations are logged at the 1st, 2nd and 4th: the first pipeline (compiled), the
        // same pair again (cached), and the root SRV pipeline (compiled).
        CHECK(count_of(mine, "ms (compiled)") == 2, "the first and the root SRV pipeline's shaders are compiled (%zu)",
              count_of(mine, "ms (compiled)"));
        CHECK(count_of(mine, "\"event\":\"root_buffer\"") == 1 && mine.find("root SRV at") != std::string::npos,
              "the plain-memory root SRV gets a host buffer, logged once (%zu)", count_of(mine, "\"event\":\"root_buffer\""));
        CHECK(count_of(mine, "console_descriptor") == 0, "every table entry read was found through its marker");
        CHECK(count_of(mine, "ms (shaders from the disk cache)") == 1, "the second pipeline's shaders come from the disk cache (%zu)",
              count_of(mine, "ms (shaders from the disk cache)"));
        CHECK(count_of(mine, "is not drawn") == 1 && mine.find("image_store") != std::string::npos,
              "the pair that is not modelled is logged once with its reason (%zu)", count_of(mine, "is not drawn"));
        CHECK(count_of(mine, "the host refused the translated pipeline") == 0, "the host accepts the translated pipelines");
    } else {
        std::printf("note: no BX_LOG_FILE; the log checks did not run\n");
    }

    for (void* object : {pull_pipeline, pull_root, view_heap, constants, table_pipeline, table_root, rtv_heap, vertices, readbacks[3],
                         readbacks[2], readbacks[1], readbacks[0], targets[3], targets[2], targets[1], targets[0], untranslatable, same_pair, pipeline, root, fence, list, allocator, queue, dev}) {
        slot<ReleaseFn>(object, kRelease)(object);
    }
    std::printf("%s: test_d3d12_console_pipeline_first_draw (%d of %d checks passed)\n", g_failed ? "FAIL" : "PASS",
                g_checks - g_failed, g_checks);
    return g_failed ? 1 : 0;
}
