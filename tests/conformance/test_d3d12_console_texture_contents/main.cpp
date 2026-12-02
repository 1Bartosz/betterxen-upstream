/*
 * Conformance test: a texture placed in title memory shows its pixels in a translated draw (#745).
 *
 * On the console a title places a texture at an address of its own memory
 * (CreatePlacedResourceX) and writes the texels there, in the texture's layout; CPU and GPU read
 * the same memory. Here the host texture is a separate resource, so its contents have to be
 * copied from the title's memory before a draw samples it.
 *
 * The pair is a program of our own in GFX10.3 assembly (the `textured` case of gfx10-translate's
 * golden files, assembled with the public LLVM assembler):
 *   vertex: reads four floats c from entry 0 of root parameter 0's table (a constant buffer) and
 *           element 0 (x, y, z, w) of the vertex; position = (c0 * x, c1 * y + c3, 0, 1),
 *           parameter 0 = (z, w, 0, 1);
 *   pixel:  samples the texture at entry 1 of the same table at (parameter 0 .x, .y) with the
 *           translation's linear sampler, and exports (r * r, g, b, a).
 * With c = (1, 1, 0, 0), a full-target quad whose (z, w) run from (0, 0) at the top left to (1, 1)
 * at the bottom right samples every texel of a texture the size of the target at its centre, so
 * pixel (x, y) is texel (x, y), with red squared.
 *
 * The texture, 16 x 16 R8G8B8A8: texel (x, y) = (x < 8 ? 255 : 0, 16 * y, 16 * x, 255). Red is 0 or
 * 255, so squaring it changes nothing. Two copies of it in title memory:
 *   1. the linear console layout (D3D12XBOX_TEXTURE_LAYOUT 0x100): rows of 64 bytes at a pitch of
 *      256 bytes, the alignment of linear console textures;
 *   2. a tiled layout (0x105), untiled through XG. The XG library here is a stand-in
 *      (fake_xg.cpp) whose layout stores the rows bottom row first; the test writes the texels in
 *      that order by hand. So this checks that the shim untiles through XG's CopyFromSubresource,
 *      not what the console's tiling is.
 * The linear texture's view is made with CreateShaderResourceView, the tiled one's with
 * CreatePlacedShaderResourceViewX (the PC description followed by the 8-byte resource location).
 * A third copy, linear like the first, has no resource object at all: its view is made with
 * CreatePlacedRawShaderResourceViewX from a resource description, the same view description and
 * the location. "Raw" there means a view of placed memory without a resource, not a byte-address
 * buffer: the target build makes the views of its menu textures this way, once per frame. These
 * are the three ways a title makes a view of a placed texture.
 * Each is drawn into its own target and read back; the expected image is the texel formula above,
 * independent of the shim. Without the copy the texture is empty and the draw is black. A placed
 * texture has one storage (#782): in round 2, a copy command out of each placed texture itself reads
 * the same texels the draw did.
 *
 * Four rounds of the three draws:
 *   1. the linear texture's memory (one page) is PAGE_NOACCESS: its copy fails (logged), the
 *      tiled texture and the one of the raw view are drawn;
 *   2. at once, with the memory readable again: the failed copy is retried at this draw, and all
 *      three textures are drawn;
 *   3. after the title rewrites the linear texture (a second texel formula) and 700 ms: the
 *      changed texture is copied again and drawn with its new texels; the unchanged ones are not
 *      copied again (the stand-in XG counts one untiling in all rounds);
 *   4. at once, the title rewrites the linear texture back, as a video rewrites its frames: the
 *      very next draw shows those texels. A texture found changed is checked again at its next
 *      draw, not after a fixed interval.
 *
 * Slots (Xbox-layout tables, ADR 0009): 2 Release; device 9 CreateCommandAllocator,
 * 14 CreateDescriptorHeap, 16 CreateRootSignature, 17 CreateConstantBufferView,
 * 18 CreateShaderResourceView, 20 CreateRenderTargetView, 27 CreateCommittedResource,
 * 36 CreateFence, 44 CreatePlacedResourceX, 46 CreatePlacedShaderResourceViewX, 48 CreateCommandQueueX,
 * 70 CreatePlacedRawShaderResourceViewX, 73 CreateCommandListX, 86 CreatePipelineState; resource 8 Map, 11 GetGPUVirtualAddress; descriptor heap 9
 * GetCPUDescriptorHandleForHeapStart; command allocator 8 Reset; resource 9 Unmap; command list 9 Close, 10 Reset, 12 DrawInstanced,
 * 16 CopyTextureRegion, 20 IASetPrimitiveTopology, 21 RSSetViewports, 22 RSSetScissorRects,
 * 25 SetPipelineState, 26 ResourceBarrier, 32 SetDescriptorHeaps, 34 SetGraphicsRootSignature,
 * 36 SetGraphicsRootDescriptorTable, 48 IASetVertexBuffers, 50 OMSetRenderTargets,
 * 52 ClearRenderTargetView; queue 10 ExecuteCommandLists, 16 Signal; fence 9 SetEventOnCompletion.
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

// Built twice: as test_d3d12_console_texture_contents, and with BX_TEST_RESERVED_TEXTURES as
// test_d3d12_console_texture_contents_reserved, where every read-only texture is a reserved
// resource whose memory is mapped when its contents are first uploaded for a draw (#782).
#ifdef BX_TEST_RESERVED_TEXTURES
#define BX_TEST_NAME "test_d3d12_console_texture_contents_reserved"
#else
#define BX_TEST_NAME "test_d3d12_console_texture_contents"
#endif

namespace {

constexpr int kRelease = 2;
constexpr int kDevCreateCommandAllocator = 9, kDevCreateDescriptorHeap = 14, kDevCreateRootSignature = 16;
constexpr int kDevCreateConstantBufferView = 17, kDevCreateShaderResourceView = 18, kDevCreateRenderTargetView = 20;
constexpr int kDevCreateCommittedResource = 27, kDevCreateFence = 36, kDevCreatePlacedResourceX = 44;
constexpr int kDevCreatePlacedShaderResourceViewX = 46, kDevCreatePlacedRawShaderResourceViewX = 70;
constexpr int kDevCreateCommandQueueX = 48, kDevCreateCommandListX = 73, kDevCreatePipelineState = 86;
constexpr int kResMap = 8, kResUnmap = 9, kResGetGpuVirtualAddress = 11, kHeapGetCpuStart = 9;
constexpr int kAllocatorReset = 8, kListReset = 10;
constexpr int kListClose = 9, kListDrawInstanced = 12, kListCopyTextureRegion = 16;
constexpr int kListIASetPrimitiveTopology = 20, kListRSSetViewports = 21, kListRSSetScissorRects = 22;
constexpr int kListSetPipelineState = 25, kListResourceBarrier = 26, kListSetDescriptorHeaps = 32;
constexpr int kListSetGraphicsRootSignature = 34, kListSetGraphicsRootDescriptorTable = 36;
constexpr int kListIASetVertexBuffers = 48, kListOMSetRenderTargets = 50, kListClearRenderTargetView = 52;
constexpr int kQueueExecuteCommandLists = 10, kQueueSignal = 16, kFenceSetEventOnCompletion = 9;

constexpr int kViews = 3;                  // linear, tiled, linear through a raw view
constexpr UINT kSize = 16;                 // texture and render target, in texels
constexpr UINT kReadPitch = 256;           // readback rows (D3D12_TEXTURE_DATA_PITCH_ALIGNMENT)
constexpr UINT kLinearPitch = 256;         // linear console layout: rows 256-byte aligned
constexpr UINT kLayoutLinear = 0x100, kLayoutTiled = 0x105;

/* s_swappc_b64 s[4:5], s[4:5] ; s_load_dwordx4 s[12:15], s[8:9] ; s_buffer_load_dwordx4 s[16:19], s[12:15] ;
 * v_mul_f32 v0, s16, v4 ; v_fma_f32 v1, s17, v5, s19 ; v_mov_b32 v2, 0 ; v_mov_b32 v3, 1.0 ;
 * exp pos0, v0, v1, v2, v3 done ; exp param0, v6, v7, v2, v3 ; s_endpgm */
const uint32_t kTableVs[] = {0xbe842104, 0xf4080304, 0xfa000000, 0xbf8cc07f, 0xf4280406, 0xfa000000, 0xbf8cc07f, 0x10000810, 0xd54b0001,
                             0x004e0a11, 0x7e040280, 0x7e0602f2, 0xf80008cf, 0x03020100, 0xf800020f, 0x03020706, 0xbf810000};
/* gfx10-translate tests/goldens/textured.ps.hex: interpolate parameter 0 .xy, load the texture
 * (entry 1) and the sampler descriptors, image_sample, v4 = v4 * v4, exp mrt0. */
const uint32_t kTexturedPs[] = {0xbe8a047e, 0xbefe0a7e, 0xbefc0302, 0xc8080000, 0xc8090001, 0xc80c0100, 0xc80d0101,
                                0xf40c0004, 0xfa000020, 0xf408030a, 0xfa000000, 0x87fe0a7e, 0xbf8cc07f, 0xf0800f08,
                                0x00600402, 0xbf8c3f70, 0x10080904, 0xf800180f, 0x07060504, 0xbf810000};

int g_checks = 0;
int g_failed = 0;

#define CHECK(cond, ...)                                                                          \
    do {                                                                                          \
        ++g_checks;                                                                               \
        if (!(cond)) {                                                                            \
            ++g_failed;                                                                           \
            std::fprintf(stderr, "FAIL: " BX_TEST_NAME ":%d: ", __LINE__);     \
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
using CreatePlacedXFn = HRESULT(STDMETHODCALLTYPE*)(void*, D3D12_GPU_VIRTUAL_ADDRESS, const D3D12_RESOURCE_DESC*,
                                                    D3D12_RESOURCE_STATES, const D3D12_CLEAR_VALUE*, REFIID, void**);
using CreateFenceFn = HRESULT(STDMETHODCALLTYPE*)(void*, UINT64, D3D12_FENCE_FLAGS, REFIID, void**);
using CreateHeapFn = HRESULT(STDMETHODCALLTYPE*)(void*, const D3D12_DESCRIPTOR_HEAP_DESC*, REFIID, void**);
using HeapStartFn = D3D12_CPU_DESCRIPTOR_HANDLE(STDMETHODCALLTYPE*)(void*);
using CreateRootFn = HRESULT(STDMETHODCALLTYPE*)(void*, UINT, const void*, SIZE_T, REFIID, void**);
using CreateRtvFn = void(STDMETHODCALLTYPE*)(void*, void*, const D3D12_RENDER_TARGET_VIEW_DESC*, D3D12_CPU_DESCRIPTOR_HANDLE);
using CreateSrvFn = void(STDMETHODCALLTYPE*)(void*, void*, const D3D12_SHADER_RESOURCE_VIEW_DESC*, D3D12_CPU_DESCRIPTOR_HANDLE);
using CreatePlacedSrvXFn = void(STDMETHODCALLTYPE*)(void*, void*, const void*, D3D12_CPU_DESCRIPTOR_HANDLE);
using CreatePlacedRawSrvXFn = void(STDMETHODCALLTYPE*)(void*, const D3D12_RESOURCE_DESC*, const void*, D3D12_CPU_DESCRIPTOR_HANDLE);
using CreateCbvFn = void(STDMETHODCALLTYPE*)(void*, const D3D12_CONSTANT_BUFFER_VIEW_DESC*, D3D12_CPU_DESCRIPTOR_HANDLE);
using CreateStreamFn = HRESULT(STDMETHODCALLTYPE*)(void*, const D3D12_PIPELINE_STATE_STREAM_DESC*, REFIID, void**);
using MapFn = HRESULT(STDMETHODCALLTYPE*)(void*, UINT, const D3D12_RANGE*, void**);
using UnmapFn = void(STDMETHODCALLTYPE*)(void*, UINT, const D3D12_RANGE*);
using ResetAllocatorFn = HRESULT(STDMETHODCALLTYPE*)(void*);
using ResetListFn = HRESULT(STDMETHODCALLTYPE*)(void*, void*, void*);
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
using SetHeapsFn = void(STDMETHODCALLTYPE*)(void*, UINT, void* const*);
using SetTableFn = void(STDMETHODCALLTYPE*)(void*, UINT, D3D12_GPU_DESCRIPTOR_HANDLE);
using SerializeRootFn = HRESULT(WINAPI*)(const D3D12_VERSIONED_ROOT_SIGNATURE_DESC*, ID3DBlob**, ID3DBlob**);
using FakeCopiesFn = LONG(__cdecl*)();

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

/* A console-style container of one stage's code, as in test_d3d12_console_pipeline_first_draw:
 * a DXBC file with one ACCC chunk (a BetterXen FSPX v1 table and the XBCH code record).
 * `fspx_stage` is 1 for pixel, 2 for vertex. */
std::vector<uint8_t> console_container(const uint32_t* words, size_t count, uint32_t fspx_stage) {
    std::vector<uint8_t> code(12 + count * 4, 0);
    put32(code, 0, 0xD5800000u);
    std::memcpy(code.data() + 12, words, count * 4);
    constexpr size_t kBase = 16, kRecord = 0x80, kCodeOffset = 0xA0;
    std::vector<uint8_t> fssm(kBase + kCodeOffset, 0);
    std::memcpy(fssm.data(), "FSSM", 4);
    for (size_t s = 0x18; s < 0x78; s += 8) put64(fssm, s, 0xDEADBEEFDEADBEEFull);
    put64(fssm, 0x30, kRecord);
    put64(fssm, kBase + kRecord, kCodeOffset);
    put64(fssm, kBase + kRecord + 8, code.size());
    fssm.insert(fssm.end(), code.begin(), code.end());
    std::vector<uint8_t> zlib = {0x78, 0x01, 0x01};
    const uint16_t len = static_cast<uint16_t>(fssm.size());
    const uint16_t nlen = static_cast<uint16_t>(~len);
    zlib.insert(zlib.end(), {static_cast<uint8_t>(len), static_cast<uint8_t>(len >> 8), static_cast<uint8_t>(nlen),
                             static_cast<uint8_t>(nlen >> 8)});
    zlib.insert(zlib.end(), fssm.begin(), fssm.end());
    const uint32_t sum = adler32(fssm);
    zlib.insert(zlib.end(), {static_cast<uint8_t>(sum >> 24), static_cast<uint8_t>(sum >> 16), static_cast<uint8_t>(sum >> 8),
                             static_cast<uint8_t>(sum)});
    std::vector<uint8_t> chunk(40 + 24, 0);
    std::memcpy(chunk.data(), "FSPX", 4);
    put32(chunk, 4, 1);
    put32(chunk, 8, 1);
    put32(chunk, 16, 1);
    put32(chunk, 20, 28);
    put32(chunk, 24, 12);
    put32(chunk, 28, fspx_stage);
    put32(chunk, 32, 6);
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
    put32(out, 28, 1);
    put32(out, 32, 36);
    std::memcpy(out.data() + 36, "ACCC", 4);
    put32(out, 40, static_cast<uint32_t>(chunk.size()));
    std::memcpy(out.data() + 44, chunk.data(), chunk.size());
    return out;
}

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

/* Texel (x, y) of the test texture, as R8G8B8A8 bytes. Variant 1 is what the title writes later:
   red swapped between the halves and green reversed. */
void texel(UINT x, UINT y, uint8_t out[4], int variant = 0) {
    out[0] = (x < kSize / 2) == (variant == 0) ? 255 : 0;
    out[1] = static_cast<uint8_t>(variant == 0 ? 16 * y : 255 - 16 * y);
    out[2] = static_cast<uint8_t>(16 * x);
    out[3] = 255;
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

size_t count_of(const std::string& text, const char* needle) {
    size_t n = 0;
    for (size_t pos = text.find(needle); pos != std::string::npos; pos = text.find(needle, pos + 1)) ++n;
    return n;
}

/* Pixels of a read-back R8G8B8A8 image that differ from the texture by more than 2 in a channel. */
unsigned wrong_pixels(const uint8_t* pixels, const char* name, int variant = 0) {
    unsigned wrong = 0;
    for (UINT y = 0; y < kSize; ++y) {
        for (UINT x = 0; x < kSize; ++x) {
            const uint8_t* p = pixels + static_cast<size_t>(y) * kReadPitch + static_cast<size_t>(x) * 4;
            uint8_t want[4];
            texel(x, y, want, variant);
            bool ok = true;
            for (int c = 0; c < 4; ++c) ok = ok && std::abs(p[c] - want[c]) <= 2;
            if (!ok) {
                if (wrong < 3) {
                    std::fprintf(stderr, "  %s pixel (%u, %u): %d %d %d %d, want %d %d %d %d\n", name, x, y, p[0], p[1], p[2], p[3],
                                 want[0], want[1], want[2], want[3]);
                }
                ++wrong;
            }
        }
    }
    return wrong;
}

} // namespace

int main() {
    char temp[MAX_PATH] = {};
    char cache[MAX_PATH + 64] = {};
    GetTempPathA(sizeof(temp), temp);
    std::snprintf(cache, sizeof(cache), "%sbx-shader-cache-%lu-%lu", temp, static_cast<unsigned long>(GetCurrentProcessId()),
                  static_cast<unsigned long>(GetTickCount()));
    SetEnvironmentVariableA("BX_CONSOLE_SHADERS", "1");
#ifdef BX_TEST_RESERVED_TEXTURES
    SetEnvironmentVariableA("BX_LAZY_TEXTURES_MIN", "0");   // even these small textures are reserved
#endif
    SetEnvironmentVariableA("BX_SHADER_CACHE", cache);

    // The stand-in XG, loaded as xg_xs.dll before the device exists (as bx-cli stages the GDK's).
    wchar_t path[MAX_PATH];
    const DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
    wchar_t* slash = n ? wcsrchr(path, L'\\') : nullptr;
    if (!slash || wcslen(path) + 40 >= MAX_PATH) return 1;
    wcscpy(slash + 1, L"texture_contents_fake_xg\\xg_xs.dll");
    HMODULE fake = LoadLibraryW(path);
    if (!fake) {
        std::fprintf(stderr, "FAIL: " BX_TEST_NAME ": the stand-in XG library did not load (error %lu)\n",
                     GetLastError());
        return 1;
    }
    auto fake_copies = reinterpret_cast<FakeCopiesFn>(reinterpret_cast<void*>(GetProcAddress(fake, "FakeXGCopies")));

    const std::string before = read_log();

    alignas(8) unsigned char title_params[80] = {};
    const UINT version = 0x20004;   // a non-zero version selects the Xbox-layout device
    std::memcpy(title_params, &version, sizeof(version));
    void* dev = nullptr;
    HRESULT hr = D3D12XboxCreateDevice(nullptr, title_params, __uuidof(ID3D12Device), &dev);
    if (hr == E_NOINTERFACE) {
        std::printf("SKIP: " BX_TEST_NAME ": host lacks the Xbox-layout device interface (E_NOINTERFACE)\n");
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
        std::printf("SKIP: " BX_TEST_NAME ": %s\n",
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

    // Root signature: one table of the title's own ranges, a CBV (entry 0) and an SRV (entry 1).
    D3D12_DESCRIPTOR_RANGE ranges[2] = {};
    ranges[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_CBV;
    ranges[0].NumDescriptors = 1;
    ranges[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    ranges[1].NumDescriptors = 1;
    ranges[1].OffsetInDescriptorsFromTableStart = 1;
    D3D12_ROOT_PARAMETER param{};
    param.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    param.DescriptorTable = {2, ranges};
    param.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    D3D12_VERSIONED_ROOT_SIGNATURE_DESC root_desc{};
    root_desc.Version = D3D_ROOT_SIGNATURE_VERSION_1_0;
    root_desc.Desc_1_0.NumParameters = 1;
    root_desc.Desc_1_0.pParameters = &param;
    root_desc.Desc_1_0.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
    ID3DBlob* root_blob = nullptr;
    hr = serialize(&root_desc, &root_blob, nullptr);
    void* root = nullptr;
    if (SUCCEEDED(hr) && root_blob) {
        hr = slot<CreateRootFn>(dev, kDevCreateRootSignature)(dev, 0, root_blob->GetBufferPointer(), root_blob->GetBufferSize(),
                                                              __uuidof(ID3D12RootSignature), &root);
    }
    CHECK(hr == S_OK && root, "CreateRootSignature hr=0x%08lx", static_cast<unsigned long>(hr));

    const std::vector<uint8_t> vs = console_container(kTableVs, sizeof(kTableVs) / 4, 2);
    const std::vector<uint8_t> ps = console_container(kTexturedPs, sizeof(kTexturedPs) / 4, 1);
    const D3D12_INPUT_ELEMENT_DESC elements[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
    };
    void* pipeline = nullptr;
    {
        Stream s;
        s.add(D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_ROOT_SIGNATURE, static_cast<ID3D12RootSignature*>(root));
        s.add(D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_VS, D3D12_SHADER_BYTECODE{vs.data(), vs.size()});
        s.add(D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PS, D3D12_SHADER_BYTECODE{ps.data(), ps.size()});
        s.add(D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_INPUT_LAYOUT, D3D12_INPUT_LAYOUT_DESC{elements, 1});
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
    CHECK(hr == S_OK && pipeline, "CreatePipelineState(textured console pair) hr=0x%08lx", static_cast<unsigned long>(hr));

    // The three textures in title memory: written first, placed after, as a loaded asset would be.
    void* memory = VirtualAlloc(nullptr, 64 * 1024, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    CHECK(memory != nullptr, "VirtualAlloc for the title memory");
    if (!memory) return 1;
    auto* linear_bytes = static_cast<uint8_t*>(memory);                 // 16 rows at 256 bytes: 4 KB
    auto* tiled_bytes = static_cast<uint8_t*>(memory) + 0x2000;         // 16 x 16 x 4 = 1 KB
    auto* raw_bytes = static_cast<uint8_t*>(memory) + 0x4000;           // linear, like the first: 4 KB
    for (UINT y = 0; y < kSize; ++y) {
        for (UINT x = 0; x < kSize; ++x) {
            texel(x, y, linear_bytes + static_cast<size_t>(y) * kLinearPitch + static_cast<size_t>(x) * 4);
            texel(x, y, tiled_bytes + (static_cast<size_t>(kSize - 1 - y) * kSize + x) * 4);   // the stand-in's layout
            texel(x, y, raw_bytes + static_cast<size_t>(y) * kLinearPitch + static_cast<size_t>(x) * 4);
        }
    }
    D3D12_RESOURCE_DESC tex_desc{};
    tex_desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    tex_desc.Width = kSize;
    tex_desc.Height = kSize;
    tex_desc.DepthOrArraySize = 1;
    tex_desc.MipLevels = 1;
    tex_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    tex_desc.SampleDesc.Count = 1;
    auto placed = slot<CreatePlacedXFn>(dev, kDevCreatePlacedResourceX);
    void* textures[2] = {};
    tex_desc.Layout = static_cast<D3D12_TEXTURE_LAYOUT>(kLayoutLinear);
    hr = placed(dev, reinterpret_cast<D3D12_GPU_VIRTUAL_ADDRESS>(linear_bytes), &tex_desc, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                nullptr, __uuidof(ID3D12Resource), &textures[0]);
    CHECK(hr == S_OK && textures[0], "CreatePlacedResourceX(linear texture) hr=0x%08lx", static_cast<unsigned long>(hr));
    tex_desc.Layout = static_cast<D3D12_TEXTURE_LAYOUT>(kLayoutTiled);
    hr = placed(dev, reinterpret_cast<D3D12_GPU_VIRTUAL_ADDRESS>(tiled_bytes), &tex_desc, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                nullptr, __uuidof(ID3D12Resource), &textures[1]);
    CHECK(hr == S_OK && textures[1], "CreatePlacedResourceX(tiled texture) hr=0x%08lx", static_cast<unsigned long>(hr));
    D3D12_RESOURCE_DESC raw_desc = tex_desc;   // the third texture is only described, never created
    raw_desc.Layout = static_cast<D3D12_TEXTURE_LAYOUT>(kLayoutLinear);

    // Render targets, readbacks, vertices and constants.
    D3D12_HEAP_PROPERTIES default_heap{}, upload_heap{}, readback_heap{};
    default_heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    upload_heap.Type = D3D12_HEAP_TYPE_UPLOAD;
    readback_heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC target_desc = tex_desc;
    target_desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    target_desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    D3D12_RESOURCE_DESC buffer_desc{};
    buffer_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    buffer_desc.Height = 1;
    buffer_desc.DepthOrArraySize = 1;
    buffer_desc.MipLevels = 1;
    buffer_desc.SampleDesc.Count = 1;
    buffer_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    auto committed = slot<CreateCommittedFn>(dev, kDevCreateCommittedResource);
    void* targets[kViews] = {};
    void* readbacks[kViews] = {};
    void* texture_readbacks[kViews] = {};   // copies out of the placed textures themselves (round 2)
    for (int i = 0; i < kViews; ++i) {
        hr = committed(dev, &default_heap, D3D12_HEAP_FLAG_NONE, &target_desc, D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr,
                       __uuidof(ID3D12Resource), &targets[i]);
        CHECK(hr == S_OK && targets[i], "render target %d hr=0x%08lx", i, static_cast<unsigned long>(hr));
        buffer_desc.Width = static_cast<UINT64>(kReadPitch) * kSize;
        hr = committed(dev, &readback_heap, D3D12_HEAP_FLAG_NONE, &buffer_desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                       __uuidof(ID3D12Resource), &readbacks[i]);
        CHECK(hr == S_OK && readbacks[i], "readback buffer %d hr=0x%08lx", i, static_cast<unsigned long>(hr));
        hr = committed(dev, &readback_heap, D3D12_HEAP_FLAG_NONE, &buffer_desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                       __uuidof(ID3D12Resource), &texture_readbacks[i]);
        CHECK(hr == S_OK && texture_readbacks[i], "texture readback buffer %d hr=0x%08lx", i, static_cast<unsigned long>(hr));
    }
    void* upload = nullptr;
    buffer_desc.Width = 64 * 1024;
    hr = committed(dev, &upload_heap, D3D12_HEAP_FLAG_NONE, &buffer_desc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                   __uuidof(ID3D12Resource), &upload);
    CHECK(hr == S_OK && upload, "upload buffer hr=0x%08lx", static_cast<unsigned long>(hr));
    D3D12_DESCRIPTOR_HEAP_DESC rtv_heap_desc{};
    rtv_heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    rtv_heap_desc.NumDescriptors = kViews;
    void* rtv_heap = nullptr;
    hr = slot<CreateHeapFn>(dev, kDevCreateDescriptorHeap)(dev, &rtv_heap_desc, __uuidof(ID3D12DescriptorHeap), &rtv_heap);
    CHECK(hr == S_OK && rtv_heap, "RTV heap hr=0x%08lx", static_cast<unsigned long>(hr));
    D3D12_DESCRIPTOR_HEAP_DESC view_heap_desc{};
    view_heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    view_heap_desc.NumDescriptors = 8;
    view_heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    void* view_heap = nullptr;
    hr = slot<CreateHeapFn>(dev, kDevCreateDescriptorHeap)(dev, &view_heap_desc, __uuidof(ID3D12DescriptorHeap), &view_heap);
    CHECK(hr == S_OK && view_heap, "CBV/SRV heap hr=0x%08lx", static_cast<unsigned long>(hr));
    bool made = queue && allocator && list && fence && root && pipeline && textures[0] && textures[1] && upload && rtv_heap && view_heap;
    for (int i = 0; i < kViews; ++i) made = made && targets[i] && readbacks[i];
    if (!made) {
        std::fprintf(stderr, "FAIL: " BX_TEST_NAME ": setup\n");
        return 1;
    }
    // Console descriptor handles are addresses; an RTV descriptor is 112 bytes there.
    D3D12_CPU_DESCRIPTOR_HANDLE rtvs[kViews];
    rtvs[0] = slot<HeapStartFn>(rtv_heap, kHeapGetCpuStart)(rtv_heap);
    for (int i = 1; i < kViews; ++i) rtvs[i].ptr = rtvs[0].ptr + static_cast<SIZE_T>(i) * 112;
    for (int i = 0; i < kViews; ++i) slot<CreateRtvFn>(dev, kDevCreateRenderTargetView)(dev, targets[i], nullptr, rtvs[i]);

    // A full-target quad (x, y, u, v) at offset 0, the constants (1, 1, 0, 0) at offset 4096.
    const float quad[] = {-1, 1, 0, 0, 1, 1, 1, 0, -1, -1, 0, 1, -1, -1, 0, 1, 1, 1, 1, 0, 1, -1, 1, 1};
    void* mapped = nullptr;
    hr = slot<MapFn>(upload, kResMap)(upload, 0, nullptr, &mapped);
    CHECK(hr == S_OK && mapped, "upload buffer Map hr=0x%08lx", static_cast<unsigned long>(hr));
    if (!mapped) return 1;
    std::memcpy(mapped, quad, sizeof(quad));
    const float scale[4] = {1.0f, 1.0f, 0.0f, 0.0f};
    std::memset(static_cast<uint8_t*>(mapped) + 4096, 0, 256);
    std::memcpy(static_cast<uint8_t*>(mapped) + 4096, scale, sizeof(scale));
    const D3D12_GPU_VIRTUAL_ADDRESS upload_va = slot<GetGpuVaFn>(upload, kResGetGpuVirtualAddress)(upload);
    const D3D12_VERTEX_BUFFER_VIEW vbv{upload_va, sizeof(quad), 16};

    // Table i (heap slots 2i, 2i+1): the constants, then texture i.
    const D3D12_CPU_DESCRIPTOR_HANDLE view_start = slot<HeapStartFn>(view_heap, kHeapGetCpuStart)(view_heap);
    const D3D12_CONSTANT_BUFFER_VIEW_DESC cbv{upload_va + 4096, 256};
    D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
    srv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv.Texture2D.MipLevels = 1;
    D3D12_GPU_DESCRIPTOR_HANDLE tables[kViews];
    for (int i = 0; i < kViews; ++i) {
        const SIZE_T base = view_start.ptr + static_cast<SIZE_T>(2 * i) * 32;
        slot<CreateCbvFn>(dev, kDevCreateConstantBufferView)(dev, &cbv, {base});
        struct alignas(8) {
            D3D12_SHADER_RESOURCE_VIEW_DESC pc;
            uint64_t location;
        } xbox_srv{srv, reinterpret_cast<uint64_t>(i == 1 ? tiled_bytes : raw_bytes)};
        if (i == 0) {
            slot<CreateSrvFn>(dev, kDevCreateShaderResourceView)(dev, textures[i], &srv, {base + 32});
        } else if (i == 1) {
            slot<CreatePlacedSrvXFn>(dev, kDevCreatePlacedShaderResourceViewX)(dev, textures[i], &xbox_srv, {base + 32});
        } else {
            slot<CreatePlacedRawSrvXFn>(dev, kDevCreatePlacedRawShaderResourceViewX)(dev, &raw_desc, &xbox_srv, {base + 32});
        }
        tables[i].ptr = base;
    }

    const D3D12_VIEWPORT viewport{0, 0, static_cast<float>(kSize), static_cast<float>(kSize), 0, 1};
    const D3D12_RECT scissor{0, 0, static_cast<LONG>(kSize), static_cast<LONG>(kSize)};
    const FLOAT grey[4] = {0.5f, 0.5f, 0.5f, 0.5f};
    // One round: the three textures drawn into their targets, then read back.
    auto run_round = [&](int round) -> bool {
        if (round > 1) {
            slot<ResetAllocatorFn>(allocator, kAllocatorReset)(allocator);
            slot<ResetListFn>(list, kListReset)(list, allocator, nullptr);
        }
        void* heaps[] = {view_heap};
        slot<SetHeapsFn>(list, kListSetDescriptorHeaps)(list, 1, heaps);
        slot<SetObjectFn>(list, kListSetGraphicsRootSignature)(list, root);
        slot<ViewportsFn>(list, kListRSSetViewports)(list, 1, &viewport);
        slot<ScissorsFn>(list, kListRSSetScissorRects)(list, 1, &scissor);
        slot<SetVbFn>(list, kListIASetVertexBuffers)(list, 0, 1, &vbv);
        slot<TopologyFn>(list, kListIASetPrimitiveTopology)(list, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        slot<SetObjectFn>(list, kListSetPipelineState)(list, pipeline);
        for (int i = 0; i < kViews; ++i) {
            if (round > 1) {   // back from the previous round's copy
                D3D12_RESOURCE_BARRIER to_rt{};
                to_rt.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                to_rt.Transition.pResource = static_cast<ID3D12Resource*>(targets[i]);
                to_rt.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
                to_rt.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
                to_rt.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
                slot<BarrierFn>(list, kListResourceBarrier)(list, 1, &to_rt);
            }
            slot<SetTableFn>(list, kListSetGraphicsRootDescriptorTable)(list, 0, tables[i]);
            slot<SetTargetsFn>(list, kListOMSetRenderTargets)(list, 1, &rtvs[i], FALSE, nullptr);
            slot<ClearFn>(list, kListClearRenderTargetView)(list, rtvs[i], grey, 0, nullptr);
            slot<DrawFn>(list, kListDrawInstanced)(list, 6, 1, 0, 0);
        }
        for (int i = 0; i < kViews; ++i) {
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
            dst.PlacedFootprint.Footprint = {DXGI_FORMAT_R8G8B8A8_UNORM, kSize, kSize, 1, kReadPitch};
            D3D12_TEXTURE_COPY_LOCATION src{};
            src.pResource = static_cast<ID3D12Resource*>(targets[i]);
            src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            slot<CopyTextureFn>(list, kListCopyTextureRegion)(list, &dst, 0, 0, 0, &src, nullptr);
        }
        if (round == 2) {
            // A copy command out of the placed texture itself, after a translated draw has read it:
            // a placed texture has one storage, so the copy sees the same texels the draw did.
            for (int i = 0; i < 2; ++i) {
                D3D12_TEXTURE_COPY_LOCATION dst{};
                dst.pResource = static_cast<ID3D12Resource*>(texture_readbacks[i]);
                dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                dst.PlacedFootprint.Footprint = {DXGI_FORMAT_R8G8B8A8_UNORM, kSize, kSize, 1, kReadPitch};
                D3D12_TEXTURE_COPY_LOCATION src{};
                src.pResource = static_cast<ID3D12Resource*>(textures[i]);
                src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                slot<CopyTextureFn>(list, kListCopyTextureRegion)(list, &dst, 0, 0, 0, &src, nullptr);
            }
        }
        CHECK(slot<CloseFn>(list, kListClose)(list) == S_OK, "round %d: list Close", round);
        void* lists[] = {list};
        slot<ExecuteFn>(queue, kQueueExecuteCommandLists)(queue, 1, lists);
        CHECK(slot<QueueSignalFn>(queue, kQueueSignal)(queue, fence, static_cast<UINT64>(round)) == S_OK, "round %d: queue Signal", round);
        HANDLE done = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        CHECK(slot<FenceEventFn>(fence, kFenceSetEventOnCompletion)(fence, static_cast<UINT64>(round), done) == S_OK, "round %d: fence event",
              round);
        const bool ok = WaitForSingleObject(done, 20000) == WAIT_OBJECT_0;
        CHECK(ok, "round %d: GPU work completes", round);
        CloseHandle(done);
        return ok;
    };
    // The image of texture i in its target after the last round: 0 when it matches `variant`.
    auto check = [&](int round, int i, int variant) {
        static const char* names[kViews] = {"linear (0x100)", "tiled through XG (0x105)",
                                            "linear (0x100) with a raw view (CreatePlacedRawShaderResourceViewX)"};
        void* result = nullptr;
        hr = slot<MapFn>(readbacks[i], kResMap)(readbacks[i], 0, nullptr, &result);
        CHECK(hr == S_OK && result, "round %d: readback %d Map hr=0x%08lx", round, i, static_cast<unsigned long>(hr));
        if (!result) return;
        const unsigned wrong = wrong_pixels(static_cast<const uint8_t*>(result), names[i], variant);
        CHECK(wrong == 0, "round %d: the draw of the %s texture in title memory shows its texels (variant %d): %u of %u pixel(s) differ",
              round, names[i], variant, wrong, kSize * kSize);
        slot<UnmapFn>(readbacks[i], kResUnmap)(readbacks[i], 0, nullptr);
    };

    // Round 1: the linear texture's memory cannot be read yet (one 4 KiB page), so its copy fails;
    // the tiled one and the one of the raw view are copied.
    DWORD old_protect = 0;
    CHECK(VirtualProtect(linear_bytes, 4096, PAGE_NOACCESS, &old_protect), "VirtualProtect(PAGE_NOACCESS)");
    if (!run_round(1)) return 1;
    check(1, 1, 0);
    check(1, 2, 0);
    // Round 2, at once (well within the 250 ms check interval): the memory is readable again and
    // the failed copy is retried at the next draw.
    CHECK(VirtualProtect(linear_bytes, 4096, PAGE_READWRITE, &old_protect), "VirtualProtect(PAGE_READWRITE)");
    if (!run_round(2)) return 1;
    for (int i = 0; i < kViews; ++i) check(2, i, 0);
    for (int i = 0; i < 2; ++i) {
        static const char* names[2] = {"linear (0x100)", "tiled through XG (0x105)"};
        void* result = nullptr;
        hr = slot<MapFn>(texture_readbacks[i], kResMap)(texture_readbacks[i], 0, nullptr, &result);
        CHECK(hr == S_OK && result, "texture readback %d Map hr=0x%08lx", i, static_cast<unsigned long>(hr));
        if (!result) continue;
        const unsigned wrong = wrong_pixels(static_cast<const uint8_t*>(result), names[i], 0);
        CHECK(wrong == 0, "a copy command out of the %s texture itself reads its texels: %u of %u pixel(s) differ", names[i], wrong,
              kSize * kSize);
        slot<UnmapFn>(texture_readbacks[i], kResUnmap)(texture_readbacks[i], 0, nullptr);
    }
    // Round 3: the title rewrites the linear texture; the others are unchanged. After the check
    // interval a draw copies the changed texture again and not the others.
    for (UINT y = 0; y < kSize; ++y) {
        for (UINT x = 0; x < kSize; ++x) texel(x, y, linear_bytes + static_cast<size_t>(y) * kLinearPitch + static_cast<size_t>(x) * 4, 1);
    }
    Sleep(700);
    if (!run_round(3)) return 1;
    check(3, 0, 1);
    check(3, 1, 0);
    check(3, 2, 0);
    // Round 4, at once: the title rewrites the linear texture back (as a video rewrites its frames);
    // the next draw shows the new texels.
    for (UINT y = 0; y < kSize; ++y) {
        for (UINT x = 0; x < kSize; ++x) texel(x, y, linear_bytes + static_cast<size_t>(y) * kLinearPitch + static_cast<size_t>(x) * 4, 0);
    }
    if (!run_round(4)) return 1;
    check(4, 0, 0);
    check(4, 1, 0);
    check(4, 2, 0);
    CHECK(fake_copies && fake_copies() == 1, "the tiled texture was untiled through XG's CopyFromSubresource once (%ld)",
          fake_copies ? fake_copies() : -1L);

    const std::string log = read_log();
    if (!log.empty()) {
        const std::string mine = log.substr(before.size() <= log.size() ? before.size() : 0);
        CHECK(count_of(mine, "console_descriptor") == 0, "every table entry read was found through its marker");
        CHECK(count_of(mine, "hr=0x80070005") == 1, "the copy from unreadable memory fails once, logged (%zu)",
              count_of(mine, "hr=0x80070005"));
        CHECK(count_of(mine, "subresource(s), hr=0x00000000") == 3,
              "three first copies succeed: the tiled one, the raw view's, and the linear one on retry (%zu)",
              count_of(mine, "subresource(s), hr=0x00000000"));
        CHECK(count_of(mine, "copied again: its title memory changed") == 2, "only the changed texture is copied again, twice (%zu)",
              count_of(mine, "copied again: its title memory changed"));
        CHECK(count_of(mine, "CreatePlacedResourceX(texture contents)") == 0,
              "no texture-contents stub is logged with translation on (%zu)", count_of(mine, "CreatePlacedResourceX(texture contents)"));
#ifdef BX_TEST_RESERVED_TEXTURES
        // The three textures whose contents were copied got their memory first; the one copied
        // from unreadable memory never did.
        CHECK(count_of(mine, "texture memory mapped at first use") == 3, "three textures mapped at first use (%zu)",
              count_of(mine, "texture memory mapped at first use"));
        CHECK(count_of(mine, "refused a reserved texture") == 0 && count_of(mine, "not mapped") == 0,
              "no reserved texture refused and no mapping failed");
#endif
    } else {
        std::printf("note: no BX_LOG_FILE; the log checks did not run\n");
    }

    for (void* object : {view_heap, rtv_heap, upload, texture_readbacks[2], texture_readbacks[1], texture_readbacks[0], readbacks[2],
                         readbacks[1], readbacks[0], targets[2], targets[1], targets[0], textures[1], textures[0],
                         pipeline, root, fence, list, allocator, queue, dev}) {
        slot<ReleaseFn>(object, kRelease)(object);
    }
    VirtualFree(memory, 0, MEM_RELEASE);
    std::printf("%s: " BX_TEST_NAME " (%d of %d checks passed)\n", g_failed ? "FAIL" : "PASS",
                g_checks - g_failed, g_checks);
    return g_failed ? 1 : 0;
}
