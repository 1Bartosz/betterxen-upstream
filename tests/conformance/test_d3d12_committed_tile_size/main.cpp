/*
 * The XMemAlloc request a committed render-target or unordered-access texture makes. On the
 * console the D3D12 runtime asks XMemAlloc (AllocatorId D3D 128, ObjectType Resource 4) for the
 * resource's memory, and a title hooking XMemAlloc can size its pool for those requests and check
 * what is left. A 2D render-target or UAV texture with one mip and one sample is laid out in 64 KB
 * tiles (64KB_R_X): 128x128 elements at 4 bytes, 128x64 at 8, per slice. The expected sizes below
 * are the tile part of the sizes the authorized GDK XG library reports for these descriptions,
 * written out here; XG's render-target compression metadata after the tiles is not modelled.
 */
#include <windows.h>
#include <d3d12.h>

#include <cstdint>
#include <cstdio>
#include <cstring>

extern "C" __declspec(dllimport) HRESULT WINAPI D3D12XboxCreateDevice(PVOID adapter, const void* params, REFIID riid,
                                                                      void** ppv);
extern "C" __declspec(dllimport) PVOID WINAPI XMemAllocDefault(SIZE_T, ULONGLONG);
extern "C" __declspec(dllimport) VOID WINAPI XMemFreeDefault(PVOID, ULONGLONG);

namespace {

constexpr ULONGLONG kD3DResource = (128ull << 16) | 4;   // AllocatorId bits 16-23, ObjectType bits 0-4
SIZE_T g_last_request = 0;

PVOID WINAPI alloc_hook(SIZE_T size, ULONGLONG attributes) {
    if ((attributes & ((0xFFull << 16) | 0x1F)) == kD3DResource) g_last_request = size;
    return XMemAllocDefault(size, attributes);
}
VOID WINAPI free_hook(PVOID address, ULONGLONG attributes) { XMemFreeDefault(address, attributes); }

constexpr int kRelease = 2, kDevGetResourceAllocationInfo = 25, kDevCreateCommittedResource = 27;
int g_failed = 0;

template <typename Fn>
Fn slot(void* object, int index) {
    return reinterpret_cast<Fn>((*static_cast<void* const* const*>(object))[index]);
}
using ReleaseFn = ULONG(STDMETHODCALLTYPE*)(void*);
using AllocationInfoFn = D3D12_RESOURCE_ALLOCATION_INFO(STDMETHODCALLTYPE*)(void*, UINT, UINT, const D3D12_RESOURCE_DESC*);
using CreateCommittedFn = HRESULT(STDMETHODCALLTYPE*)(void*, const D3D12_HEAP_PROPERTIES*, D3D12_HEAP_FLAGS,
                                                      const D3D12_RESOURCE_DESC*, D3D12_RESOURCE_STATES,
                                                      const D3D12_CLEAR_VALUE*, REFIID, void**);

D3D12_RESOURCE_DESC texture(UINT64 w, UINT h, UINT16 slices, DXGI_FORMAT format, D3D12_RESOURCE_FLAGS flags) {
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    d.Width = w;
    d.Height = h;
    d.DepthOrArraySize = slices;
    d.MipLevels = 1;
    d.Format = format;
    d.SampleDesc.Count = 1;
    d.Flags = flags;
    return d;
}

// Creates the resource and returns the size of the XMemAlloc request it made (0 on failure).
SIZE_T request_for(void* dev, const D3D12_RESOURCE_DESC& desc) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    g_last_request = 0;
    void* resource = nullptr;
    const HRESULT hr = slot<CreateCommittedFn>(dev, kDevCreateCommittedResource)(
        dev, &heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COMMON, nullptr, __uuidof(ID3D12Resource), &resource);
    if (FAILED(hr) || !resource) return 0;
    slot<ReleaseFn>(resource, kRelease)(resource);
    return g_last_request;
}

void expect(const char* what, SIZE_T got, SIZE_T want) {
    std::printf("%-44s request=0x%llx expected=0x%llx\n", what, static_cast<unsigned long long>(got),
                static_cast<unsigned long long>(want));
    if (got != want) {
        std::fprintf(stderr, "FAIL: test_d3d12_committed_tile_size: %s\n", what);
        ++g_failed;
    }
}

}  // namespace

struct AllocationHooks {
    PVOID(WINAPI* alloc)(SIZE_T, ULONGLONG);
    VOID(WINAPI* free)(PVOID, ULONGLONG);
};
extern "C" __declspec(dllexport) AllocationHooks __XMemAllocationHooks__ = {alloc_hook, free_hook};

int main() {
    alignas(8) unsigned char title_params[80] = {};
    const UINT version = 0x20004;   // a non-zero version selects the Xbox-layout device
    std::memcpy(title_params, &version, sizeof(version));
    void* dev = nullptr;
    HRESULT hr = D3D12XboxCreateDevice(nullptr, title_params, __uuidof(ID3D12Device), &dev);
    if (hr == E_NOINTERFACE) {
        std::printf("SKIP: test_d3d12_committed_tile_size: host lacks the Xbox-layout device interface\n");
        return 77;
    }
    if (FAILED(hr) || !dev) {
        std::fprintf(stderr, "FAIL: device creation hr=0x%08lx\n", static_cast<unsigned long>(hr));
        return 1;
    }
    constexpr auto RT = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    constexpr auto UAV = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    constexpr SIZE_T k64K = 64 * 1024;

    expect("1920x1080 RGBA8 RT+UAV: 15x9 tiles",
           request_for(dev, texture(1920, 1080, 1, DXGI_FORMAT_R8G8B8A8_UNORM, RT | UAV)), 135 * k64K);
    expect("3840x2160 RGBA8 RT: 30x17 tiles",
           request_for(dev, texture(3840, 2160, 1, DXGI_FORMAT_R8G8B8A8_UNORM, RT)), 510 * k64K);
    expect("1920x1080 RGBA16F UAV: 15x17 tiles",
           request_for(dev, texture(1920, 1080, 1, DXGI_FORMAT_R16G16B16A16_FLOAT, UAV)), 255 * k64K);
    expect("1920x1080 RGBA8 RT+UAV x4 slices",
           request_for(dev, texture(1920, 1080, 4, DXGI_FORMAT_R8G8B8A8_UNORM, RT | UAV)), 4 * 135 * k64K);
    expect("64x64 RGBA8 RT: one tile",
           request_for(dev, texture(64, 64, 1, DXGI_FORMAT_R8G8B8A8_UNORM, RT)), k64K);

    // Outside that scope (no render-target or UAV flag) the request stays the host's size.
    const D3D12_RESOURCE_DESC sampled = texture(1920, 1080, 1, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_NONE);
    const D3D12_RESOURCE_ALLOCATION_INFO host =
        slot<AllocationInfoFn>(dev, kDevGetResourceAllocationInfo)(dev, 0, 1, &sampled);
    expect("1920x1080 RGBA8 sampled only: host size", request_for(dev, sampled), static_cast<SIZE_T>(host.SizeInBytes));

    slot<ReleaseFn>(dev, kRelease)(dev);
    if (g_failed) return 1;
    std::puts("PASS: test_d3d12_committed_tile_size");
    return 0;
}
