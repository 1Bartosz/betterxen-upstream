/*
 * Conformance test: PresentX composes its planes (authorized GDK documentation, "Hardware overlays").
 *
 * The documented contract: plane 0 is the background plane and plane 1 the HUD plane in front of
 * it; content is premultiplied alpha; a plane's source rectangle (pSrcViewRects) is in texels of
 * its resource and its destination rectangle (pDestPlacementBase, a D3D12XBOX_VIEW_RECT) is
 * normalized to the output. So a pixel of the output is hud.rgb + background.rgb * (1 - hud.a).
 *
 * Two planes of our own, made with clears:
 *   plane 0, 64 x 64:   opaque red (1, 0, 0, 1);
 *   plane 1, 128 x 128: left half premultiplied half-transparent green (0, 0.5, 0, 0.5), right half
 *                       transparent (0, 0, 0, 0).
 * Present 1 shows both over the whole output (no rectangles). Expected, from the formula alone:
 *   left half  (0 + 1 * 0.5, 0.5 + 0, 0) = (128, 128, 0) in 8 bits (+-3),
 *   right half (1, 0, 0) = (255, 0, 0).
 * Present 2 shows plane 1's left half (source rectangle 0, 0, 64, 128) in the output's right half
 * (destination 0.5, 0, 1, 1): left half red, right half (128, 128, 0).
 * Presents 3 and 4 give plane 0 as two resources (a colour/alpha pair) and pass ViewCount 2 in
 * D3D12XBOX_PRESENT_PARAMETERS. Only the first resource and view are composed (frame 3 is frame 1's
 * left half), and each limit is logged once (`only its first resource is composed`, `only the first
 * view is composed`), not dropped silently.
 *
 * The output is read from the frame dump (BX_PRESENT_DUMP, every present): a BMP of the composed
 * frame, downscaled 4x (16 x 16 here), 24-bit, bottom row first. Pixels next to the half-way line
 * are not checked (bilinear scaling).
 *
 * Without composition, plane 0 alone is copied to the window: the frame is red everywhere and the
 * green halves fail.
 *
 * Slots (Xbox-layout tables, ADR 0009): 2 Release; device 9 CreateCommandAllocator,
 * 14 CreateDescriptorHeap, 20 CreateRenderTargetView, 27 CreateCommittedResource, 36 CreateFence,
 * 48 CreateCommandQueueX, 73 CreateCommandListX; descriptor heap 9 GetCPUDescriptorHandleForHeapStart;
 * command list 9 Close, 26 ResourceBarrier, 52 ClearRenderTargetView; queue 10 ExecuteCommandLists,
 * 16 Signal, 32 PresentX; fence 9 SetEventOnCompletion.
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
constexpr int kDevCreateCommandAllocator = 9, kDevCreateDescriptorHeap = 14, kDevCreateRenderTargetView = 20;
constexpr int kDevCreateCommittedResource = 27, kDevCreateFence = 36, kDevCreateCommandQueueX = 48, kDevCreateCommandListX = 73;
constexpr int kHeapGetCpuStart = 9;
constexpr int kListClose = 9, kListResourceBarrier = 26, kListClearRenderTargetView = 52;
constexpr int kQueueExecuteCommandLists = 10, kQueueSignal = 16, kQueuePresentX = 32, kFenceSetEventOnCompletion = 9;

constexpr UINT kBackground = 64, kHud = 128, kDump = kBackground / 4;

struct PlaneParameters {   // D3D12XBOX_PRESENT_PLANE_PARAMETERS
    UINT64 Token;
    UINT ResourceCount;
    void** ppResources;
    D3D12_RECT* pSrcViewRects;
    void* pDestPlacementBase;
    UINT ColorSpace;
    UINT ScaleFilter;
    UINT ExtendedDescCount;
    void* pExtendedDescs;
    UINT Flags;
};
static_assert(sizeof(PlaneParameters) == 72, "D3D12XBOX_PRESENT_PLANE_PARAMETERS");
struct ViewRect {   // D3D12XBOX_VIEW_RECT
    float left, top, right, bottom;
};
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
using CreateCommittedFn = HRESULT(STDMETHODCALLTYPE*)(void*, const D3D12_HEAP_PROPERTIES*, D3D12_HEAP_FLAGS,
                                                      const D3D12_RESOURCE_DESC*, D3D12_RESOURCE_STATES,
                                                      const D3D12_CLEAR_VALUE*, REFIID, void**);
using CreateFenceFn = HRESULT(STDMETHODCALLTYPE*)(void*, UINT64, D3D12_FENCE_FLAGS, REFIID, void**);
using CreateHeapFn = HRESULT(STDMETHODCALLTYPE*)(void*, const D3D12_DESCRIPTOR_HEAP_DESC*, REFIID, void**);
using HeapStartFn = D3D12_CPU_DESCRIPTOR_HANDLE(STDMETHODCALLTYPE*)(void*);
using CreateRtvFn = void(STDMETHODCALLTYPE*)(void*, void*, const D3D12_RENDER_TARGET_VIEW_DESC*, D3D12_CPU_DESCRIPTOR_HANDLE);
using CloseFn = HRESULT(STDMETHODCALLTYPE*)(void*);
using BarrierFn = UINT(STDMETHODCALLTYPE*)(void*, UINT, const D3D12_RESOURCE_BARRIER*);
using ClearFn = void(STDMETHODCALLTYPE*)(void*, D3D12_CPU_DESCRIPTOR_HANDLE, const FLOAT*, UINT, const D3D12_RECT*);
using ExecuteFn = void(STDMETHODCALLTYPE*)(void*, UINT, void* const*);
using QueueSignalFn = HRESULT(STDMETHODCALLTYPE*)(void*, void*, UINT64);
using FenceEventFn = HRESULT(STDMETHODCALLTYPE*)(void*, UINT64, HANDLE);
using PresentFn = HRESULT(STDMETHODCALLTYPE*)(void*, UINT, const PlaneParameters*, const void*);

int g_checks = 0, g_failed = 0;
#define CHECK(cond, ...)                                                                      \
    do {                                                                                      \
        ++g_checks;                                                                           \
        if (!(cond)) {                                                                        \
            ++g_failed;                                                                       \
            std::fprintf(stderr, "FAIL: test_d3d12_presentx_planes:%d: ", __LINE__);          \
            std::fprintf(stderr, __VA_ARGS__);                                                \
            std::fprintf(stderr, "\n");                                                       \
        }                                                                                     \
    } while (0)

/* The dumped frame `n` as rows of (r, g, b), top row first; empty when it cannot be read. */
std::vector<uint8_t> read_dump(const char* folder, unsigned n, UINT* w, UINT* h) {
    char path[MAX_PATH + 32];
    std::snprintf(path, sizeof(path), "%s\\frame_%06u.bmp", folder, n);
    std::vector<uint8_t> file;
    if (FILE* f = std::fopen(path, "rb")) {
        uint8_t buffer[4096];
        size_t got;
        while ((got = std::fread(buffer, 1, sizeof(buffer), f)) > 0) file.insert(file.end(), buffer, buffer + got);
        std::fclose(f);
    }
    if (file.size() < 54 || file[0] != 'B' || file[1] != 'M') return {};
    uint32_t offset = 0;
    int32_t width = 0, height = 0;
    std::memcpy(&offset, &file[10], 4);
    std::memcpy(&width, &file[18], 4);
    std::memcpy(&height, &file[22], 4);
    if (width <= 0 || height <= 0 || file[28] != 24) return {};
    const size_t stride = (static_cast<size_t>(width) * 3 + 3) & ~size_t(3);
    if (file.size() < offset + stride * static_cast<size_t>(height)) return {};
    std::vector<uint8_t> rgb(static_cast<size_t>(width) * height * 3);
    for (int y = 0; y < height; ++y) {
        const uint8_t* row = &file[offset + stride * static_cast<size_t>(height - 1 - y)];
        for (int x = 0; x < width; ++x) {
            uint8_t* out = &rgb[(static_cast<size_t>(y) * width + x) * 3];
            out[0] = row[x * 3 + 2];
            out[1] = row[x * 3 + 1];
            out[2] = row[x * 3 + 0];
        }
    }
    *w = static_cast<UINT>(width);
    *h = static_cast<UINT>(height);
    return rgb;
}

/* Pixels of columns [x0, x1) of the dump that differ from (r, g, b) by more than 3. */
unsigned wrong(const std::vector<uint8_t>& rgb, UINT w, UINT h, UINT x0, UINT x1, int r, int g, int b, const char* what) {
    unsigned bad = 0;
    for (UINT y = 1; y + 1 < h; ++y) {
        for (UINT x = x0; x < x1; ++x) {
            const uint8_t* p = &rgb[(static_cast<size_t>(y) * w + x) * 3];
            if (std::abs(p[0] - r) > 3 || std::abs(p[1] - g) > 3 || std::abs(p[2] - b) > 3) {
                if (bad++ < 2) std::fprintf(stderr, "  %s (%u, %u): %d %d %d, want %d %d %d\n", what, x, y, p[0], p[1], p[2], r, g, b);
            }
        }
    }
    return bad;
}

LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM w, LPARAM l) { return DefWindowProcW(window, message, w, l); }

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
    GetTempPathA(sizeof(temp), temp);
    char folder[MAX_PATH + 64] = {};
    std::snprintf(folder, sizeof(folder), "%sbx-presentx-planes-%lu-%lu", temp, static_cast<unsigned long>(GetCurrentProcessId()),
                  static_cast<unsigned long>(GetTickCount()));
    CreateDirectoryA(folder, nullptr);
    SetEnvironmentVariableA("BX_PRESENT_DUMP", folder);
    SetEnvironmentVariableA("BX_PRESENT_DUMP_EVERY", "1");

    // PresentX shows frames on the title's visible top-level window.
    WNDCLASSW wc{};
    wc.lpfnWndProc = window_proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"bx_presentx_planes";
    RegisterClassW(&wc);
    HWND window = CreateWindowExW(0, wc.lpszClassName, L"presentx planes", WS_OVERLAPPEDWINDOW, 0, 0, 200, 200, nullptr, nullptr,
                                  wc.hInstance, nullptr);
    CHECK(window != nullptr, "CreateWindowExW");
    if (!window) return 1;
    ShowWindow(window, SW_SHOWNOACTIVATE);

    alignas(8) unsigned char title_params[80] = {};
    const UINT version = 0x20004;   // a non-zero version selects the Xbox-layout device
    std::memcpy(title_params, &version, sizeof(version));
    void* dev = nullptr;
    HRESULT hr = D3D12XboxCreateDevice(nullptr, title_params, __uuidof(ID3D12Device), &dev);
    if (hr == E_NOINTERFACE) {
        std::printf("SKIP: test_d3d12_presentx_planes: host lacks the Xbox-layout device interface (E_NOINTERFACE)\n");
        return 77;
    }
    CHECK(hr == S_OK && dev, "Xbox-layout device creation hr=0x%08lx", static_cast<unsigned long>(hr));
    if (!dev) return 1;
    if (!LoadLibraryA("dxcompiler.dll")) {
        std::printf("SKIP: test_d3d12_presentx_planes: no dxcompiler.dll beside the shims (run with bx-cli run --gdk-libraries)\n");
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

    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    void* planes[2] = {};
    const UINT sizes[2] = {kBackground, kHud};
    for (int i = 0; i < 2; ++i) {
        desc.Width = sizes[i];
        desc.Height = sizes[i];
        hr = slot<CreateCommittedFn>(dev, kDevCreateCommittedResource)(dev, &heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                                       D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr,
                                                                       __uuidof(ID3D12Resource), &planes[i]);
        CHECK(hr == S_OK && planes[i], "plane %d texture hr=0x%08lx", i, static_cast<unsigned long>(hr));
    }
    D3D12_DESCRIPTOR_HEAP_DESC heap_desc{};
    heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    heap_desc.NumDescriptors = 2;
    void* rtv_heap = nullptr;
    hr = slot<CreateHeapFn>(dev, kDevCreateDescriptorHeap)(dev, &heap_desc, __uuidof(ID3D12DescriptorHeap), &rtv_heap);
    CHECK(hr == S_OK && rtv_heap, "RTV heap hr=0x%08lx", static_cast<unsigned long>(hr));
    if (!queue || !allocator || !list || !fence || !planes[0] || !planes[1] || !rtv_heap) {
        std::fprintf(stderr, "FAIL: test_d3d12_presentx_planes: setup\n");
        return 1;
    }
    // Console descriptor handles are addresses; an RTV descriptor is 112 bytes there.
    D3D12_CPU_DESCRIPTOR_HANDLE rtvs[2];
    rtvs[0] = slot<HeapStartFn>(rtv_heap, kHeapGetCpuStart)(rtv_heap);
    rtvs[1].ptr = rtvs[0].ptr + 112;
    for (int i = 0; i < 2; ++i) slot<CreateRtvFn>(dev, kDevCreateRenderTargetView)(dev, planes[i], nullptr, rtvs[i]);

    const FLOAT red[4] = {1, 0, 0, 1};
    const FLOAT clear[4] = {0, 0, 0, 0};
    const FLOAT half_green[4] = {0, 0.5f, 0, 0.5f};
    const D3D12_RECT hud_left{0, 0, static_cast<LONG>(kHud / 2), static_cast<LONG>(kHud)};
    slot<ClearFn>(list, kListClearRenderTargetView)(list, rtvs[0], red, 0, nullptr);
    slot<ClearFn>(list, kListClearRenderTargetView)(list, rtvs[1], clear, 0, nullptr);
    slot<ClearFn>(list, kListClearRenderTargetView)(list, rtvs[1], half_green, 1, &hud_left);
    for (int i = 0; i < 2; ++i) {   // presentable (PRESENT, i.e. COMMON) for PresentX
        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = static_cast<ID3D12Resource*>(planes[i]);
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_COMMON;
        slot<BarrierFn>(list, kListResourceBarrier)(list, 1, &b);
    }
    CHECK(slot<CloseFn>(list, kListClose)(list) == S_OK, "list Close");
    void* lists[] = {list};
    slot<ExecuteFn>(queue, kQueueExecuteCommandLists)(queue, 1, lists);
    slot<QueueSignalFn>(queue, kQueueSignal)(queue, fence, 1);
    HANDLE done = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    slot<FenceEventFn>(fence, kFenceSetEventOnCompletion)(fence, 1, done);
    CHECK(WaitForSingleObject(done, 20000) == WAIT_OBJECT_0, "the clears complete");
    CloseHandle(done);

    auto present = slot<PresentFn>(queue, kQueuePresentX);
    PlaneParameters p[2] = {};
    for (int i = 0; i < 2; ++i) {
        p[i].ResourceCount = 1;
        p[i].ppResources = &planes[i];
        p[i].ColorSpace = 0;   // DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709
    }
    // Present 1: both planes over the whole output.
    hr = present(queue, 2, p, nullptr);
    CHECK(hr == S_OK, "PresentX(two planes) hr=0x%08lx", static_cast<unsigned long>(hr));
    // Present 2: plane 1's left half in the output's right half.
    D3D12_RECT source{0, 0, static_cast<LONG>(kHud / 2), static_cast<LONG>(kHud)};
    ViewRect right_half{0.5f, 0.0f, 1.0f, 1.0f};
    p[1].pSrcViewRects = &source;
    p[1].pDestPlacementBase = &right_half;
    hr = present(queue, 2, p, nullptr);
    CHECK(hr == S_OK, "PresentX(two planes, rectangles) hr=0x%08lx", static_cast<unsigned long>(hr));
    // Present 3: plane 0 given as a colour/alpha pair and two views (D3D12XBOX_PRESENT_PARAMETERS
    // ViewCount at offset 4). Only the first resource and view are composed: the frame is frame 1's,
    // and each limit is logged once.
    const std::string log_before = read_log();
    void* pair[2] = {planes[0], planes[1]};
    p[0].ResourceCount = 2;
    p[0].ppResources = pair;
    p[1].pSrcViewRects = nullptr;
    p[1].pDestPlacementBase = nullptr;
    struct {
        float ImmediateThresholdPercent;
        UINT ViewCount;
        UINT ExtendedDescCount;
        void* pExtendedDescs;
        UINT Flags;
    } params{0.0f, 2, 0, nullptr, 0};
    hr = present(queue, 2, p, &params);
    CHECK(hr == S_OK, "PresentX(colour/alpha pair, two views) hr=0x%08lx", static_cast<unsigned long>(hr));
    hr = present(queue, 2, p, &params);
    CHECK(hr == S_OK, "PresentX(again) hr=0x%08lx", static_cast<unsigned long>(hr));

    UINT w = 0, h = 0;
    std::vector<uint8_t> first = read_dump(folder, 1, &w, &h);
    CHECK(!first.empty() && w == kDump && h == kDump, "frame 1 is dumped at %ux%u (got %ux%u)", kDump, kDump, w, h);
    if (!first.empty() && w == kDump && h == kDump) {
        CHECK(wrong(first, w, h, 1, kDump / 2 - 1, 128, 128, 0, "frame 1 left") == 0,
              "frame 1, left half: half-transparent green over red is (128, 128, 0)");
        CHECK(wrong(first, w, h, kDump / 2 + 1, kDump - 1, 255, 0, 0, "frame 1 right") == 0,
              "frame 1, right half: the transparent HUD shows the red background");
    }
    std::vector<uint8_t> second = read_dump(folder, 2, &w, &h);
    CHECK(!second.empty() && w == kDump && h == kDump, "frame 2 is dumped at %ux%u (got %ux%u)", kDump, kDump, w, h);
    if (!second.empty() && w == kDump && h == kDump) {
        CHECK(wrong(second, w, h, 1, kDump / 2 - 1, 255, 0, 0, "frame 2 left") == 0, "frame 2, left half: no HUD, red");
        CHECK(wrong(second, w, h, kDump / 2 + 1, kDump - 1, 128, 128, 0, "frame 2 right") == 0,
              "frame 2, right half: the HUD's left half placed there, (128, 128, 0)");
    }

    std::vector<uint8_t> third = read_dump(folder, 3, &w, &h);
    CHECK(!third.empty() && w == kDump && h == kDump, "frame 3 is dumped at %ux%u (got %ux%u)", kDump, kDump, w, h);
    if (!third.empty() && w == kDump && h == kDump) {
        CHECK(wrong(third, w, h, 1, kDump / 2 - 1, 128, 128, 0, "frame 3 left") == 0,
              "frame 3, left half: plane 0's first resource only, as frame 1");
    }
    const std::string log = read_log();
    if (!log.empty()) {
        const std::string mine = log.substr(log_before.size() <= log.size() ? log_before.size() : 0);
        CHECK(count_of(mine, "only its first resource is composed") == 1, "the colour/alpha pair is logged once (%zu)",
              count_of(mine, "only its first resource is composed"));
        CHECK(count_of(mine, "only the first view is composed") == 1, "two views are logged once (%zu)",
              count_of(mine, "only the first view is composed"));
    } else {
        std::printf("note: no BX_LOG_FILE; the log checks did not run\n");
    }

    for (void* object : {rtv_heap, planes[1], planes[0], fence, list, allocator, queue, dev}) {
        slot<ReleaseFn>(object, kRelease)(object);
    }
    DestroyWindow(window);
    std::printf("%s: test_d3d12_presentx_planes (%d of %d checks passed)\n", g_failed ? "FAIL" : "PASS", g_checks - g_failed,
                g_checks);
    return g_failed ? 1 : 0;
}
