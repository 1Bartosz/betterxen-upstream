/*
 * GetResourceAllocationInfo for console texture layouts, answered by the GDK's XG library.
 *
 * Console textures carry a tiled layout (D3D12XBOX_TEXTURE_LAYOUT, 0x100 | swizzle mode), and a
 * title sizes its loads and placements from the allocation size the device reports. When the
 * GDK's XG library is the loaded xg_xs.dll, d3d12_xs answers console layouts with XG's size and
 * base alignment. A texture whose Layout is D3D12_TEXTURE_LAYOUT_UNKNOWN is a console texture too:
 * on the console UNKNOWN selects the default tiling (GDK documentation of XG_RESOURCE_DESC::Layout),
 * so XG answers it with the layout left UNKNOWN (#708). Buffers keep the host's answer. Several
 * descriptions are laid out one after another at their alignments (Direct3D 12 rules), the total
 * aligned to the largest.
 *
 * The library here is a stand-in with answers this test computes (fake_xg.cpp), not Microsoft's.
 * The test also checks that the shim enabled XG's exclusive locking at device creation.
 */
#include <windows.h>
#include <d3d12.h>

#include <cstdint>
#include <cstdio>
#include <cstring>

extern "C" __declspec(dllimport) HRESULT WINAPI D3D12XboxCreateDevice(PVOID adapter, const void* params, REFIID riid,
                                                                      void** ppv);

namespace {

constexpr int kRelease = 2, kDevGetResourceAllocationInfo = 25;
int g_failed = 0;

template <typename Fn>
Fn slot(void* object, int index) {
    return reinterpret_cast<Fn>((*static_cast<void* const* const*>(object))[index]);
}
using ReleaseFn = ULONG(STDMETHODCALLTYPE*)(void*);
using AllocationInfoFn = D3D12_RESOURCE_ALLOCATION_INFO(STDMETHODCALLTYPE*)(void*, UINT, UINT, const D3D12_RESOURCE_DESC*);

D3D12_RESOURCE_DESC texture(UINT64 w, UINT h, UINT16 slices, DXGI_FORMAT format, UINT layout) {
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    d.Width = w;
    d.Height = h;
    d.DepthOrArraySize = slices;
    d.MipLevels = 1;
    d.Format = format;
    d.SampleDesc.Count = 1;
    d.Layout = static_cast<D3D12_TEXTURE_LAYOUT>(layout);
    return d;
}

// The stand-in library's answer (fake_xg.cpp), written out independently here.
UINT64 fake_size(const D3D12_RESOURCE_DESC& d) {
    return d.Width * d.Height * d.DepthOrArraySize * 16ull + (static_cast<UINT>(d.Layout) & 0xFF) * 0x1000ull;
}
UINT64 fake_alignment(const D3D12_RESOURCE_DESC& d) { return static_cast<UINT>(d.Layout) == 0x109 ? 0x10000 : 0x1000; }

void expect(const char* what, UINT64 got, UINT64 want) {
    std::printf("%-52s got=0x%llx expected=0x%llx\n", what, static_cast<unsigned long long>(got),
                static_cast<unsigned long long>(want));
    if (got != want) {
        std::fprintf(stderr, "FAIL: test_d3d12_gdk_xg_sizes: %s\n", what);
        ++g_failed;
    }
}

}  // namespace

int main() {
    // Load the stand-in as xg_xs.dll before the device exists, as bx-cli stages the GDK's.
    wchar_t path[MAX_PATH];
    const DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
    wchar_t* slash = n ? wcsrchr(path, L'\\') : nullptr;
    if (!slash || wcslen(path) + 32 >= MAX_PATH) return 1;
    wcscpy(slash + 1, L"gdk_xg_fake\\xg_xs.dll");
    HMODULE fake = LoadLibraryW(path);
    if (!fake) {
        std::fprintf(stderr, "FAIL: test_d3d12_gdk_xg_sizes: the stand-in XG library did not load (error %lu)\n", GetLastError());
        return 1;
    }
    using LockingFn = LONG(__cdecl*)();
    auto locking = reinterpret_cast<LockingFn>(reinterpret_cast<void*>(GetProcAddress(fake, "FakeXGLockingEnabled")));

    alignas(8) unsigned char title_params[80] = {};
    const UINT version = 0x20004;   // a non-zero version selects the Xbox-layout device
    std::memcpy(title_params, &version, sizeof(version));
    void* dev = nullptr;
    HRESULT hr = D3D12XboxCreateDevice(nullptr, title_params, __uuidof(ID3D12Device), &dev);
    if (hr == E_NOINTERFACE) {
        std::printf("SKIP: test_d3d12_gdk_xg_sizes: host lacks the Xbox-layout device interface\n");
        return 77;
    }
    if (FAILED(hr) || !dev) {
        std::fprintf(stderr, "FAIL: device creation hr=0x%08lx\n", static_cast<unsigned long>(hr));
        return 1;
    }
    expect("XG exclusive locking enabled at device creation", locking ? static_cast<UINT64>(locking()) : 0, 1);

    const auto info = slot<AllocationInfoFn>(dev, kDevGetResourceAllocationInfo);

    // One console texture: XG's size and alignment.
    const D3D12_RESOURCE_DESC tiled = texture(128, 4, 1, DXGI_FORMAT_R16G16B16A16_UNORM, 0x105);
    D3D12_RESOURCE_ALLOCATION_INFO got = info(dev, 0, 1, &tiled);
    expect("128x4 RGBA16 layout 0x105: size", got.SizeInBytes, fake_size(tiled));
    expect("128x4 RGBA16 layout 0x105: alignment", got.Alignment, fake_alignment(tiled));

    const D3D12_RESOURCE_DESC big = texture(256, 256, 6, DXGI_FORMAT_BC7_UNORM, 0x109);
    got = info(dev, 0, 1, &big);
    expect("256x256x6 BC7 layout 0x109: size", got.SizeInBytes, fake_size(big));
    expect("256x256x6 BC7 layout 0x109: alignment", got.Alignment, fake_alignment(big));

    // A texture left at Layout UNKNOWN, as a title sizes its loads (#708: 128x4 RGBA16, 4 KB
    // alignment asked): XG's answer for the layout as given, not the host's.
    D3D12_RESOURCE_DESC unknown = texture(128, 4, 1, DXGI_FORMAT_R16G16B16A16_UNORM, D3D12_TEXTURE_LAYOUT_UNKNOWN);
    unknown.Alignment = 0x1000;
    got = info(dev, 0, 1, &unknown);
    expect("128x4 RGBA16 layout UNKNOWN: size", got.SizeInBytes, fake_size(unknown));
    expect("128x4 RGBA16 layout UNKNOWN: alignment", got.Alignment, fake_alignment(unknown));

    // A buffer keeps the host's answer (XG's stand-in would answer Width * 16).
    D3D12_RESOURCE_DESC buffer{};
    buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    buffer.Width = 0x10000;
    buffer.Height = 1;
    buffer.DepthOrArraySize = 1;
    buffer.MipLevels = 1;
    buffer.Format = DXGI_FORMAT_UNKNOWN;
    buffer.SampleDesc.Count = 1;
    buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    const D3D12_RESOURCE_ALLOCATION_INFO host = info(dev, 0, 1, &buffer);
    expect("buffer: host size is answered", host.SizeInBytes >= buffer.Width && host.SizeInBytes != UINT64_MAX &&
                                                host.SizeInBytes != buffer.Width * 16, 1);

    // Console texture then buffer: each at its alignment, in order; total alignment the largest.
    const D3D12_RESOURCE_DESC pair[2] = {tiled, buffer};
    got = info(dev, 0, 2, pair);
    const UINT64 second = (fake_size(tiled) + host.Alignment - 1) / host.Alignment * host.Alignment;
    expect("console texture + buffer: total size", got.SizeInBytes, second + host.SizeInBytes);
    expect("console texture + buffer: total alignment", got.Alignment,
           host.Alignment > fake_alignment(tiled) ? host.Alignment : fake_alignment(tiled));

    slot<ReleaseFn>(dev, kRelease)(dev);
    if (g_failed) return 1;
    std::puts("PASS: test_d3d12_gdk_xg_sizes");
    return 0;
}
