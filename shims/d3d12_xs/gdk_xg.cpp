/* Console texture layouts through the GDK's own XG library (see gdk_xg.h).
 *
 * The documented interface (GDK xg_xs.h):
 *   HRESULT XGCreateTextureComputer(const XG_RESOURCE_DESC*, XGTextureAddressComputer**);
 *   XG_RESOURCE_DESC has the field order and sizes of D3D12_RESOURCE_DESC, with
 *   XG12_RESOURCE_MISC_FLAG in place of D3D12_RESOURCE_FLAGS; the title's console flags
 *   (render target, depth, UAV, deny-compression) are those values.
 *   XGTextureAddressComputer vtable: 0 AddRef, 1 Release, 2 GetResourceLayout,
 *   3 GetResourceSizeBytes, 4 GetResourceBaseAlignmentBytes, 5 GetMipLevelOffsetBytes,
 *   6 GetTexelElementOffsetBytes, 7 GetTexelCoordinate, 8 CopyIntoSubresource,
 *   9 CopyFromSubresource(linear destination, plane, subresource, sample, tiled base, row pitch,
 *   slice pitch): the untiled copy of one subresource.
 *   void XGEnableExclusiveLocking(BOOL), to be called before any computer is created.
 */
#include "gdk_xg.h"

#include "bx_log.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <vector>

namespace {

struct XgComputer;
struct XgComputerVtbl {
    ULONG(__cdecl* AddRef)(XgComputer*);
    ULONG(__cdecl* Release)(XgComputer*);
    void* GetResourceLayout;
    UINT64 (*GetResourceSizeBytes)(XgComputer*);
    UINT64 (*GetResourceBaseAlignmentBytes)(XgComputer*);
    void* GetMipLevelOffsetBytes;
    void* GetTexelElementOffsetBytes;
    void* GetTexelCoordinate;
    void* CopyIntoSubresource;
    HRESULT(__cdecl* CopyFromSubresource)(XgComputer*, void* linear, UINT32 plane, UINT32 subresource, UINT32 sample,
                                          const void* tiled_base, UINT32 row_pitch, UINT32 slice_pitch);
};
struct XgComputer {
    const XgComputerVtbl* vtbl;
};
using CreateTextureComputerFn = HRESULT(__cdecl*)(const D3D12_RESOURCE_DESC*, XgComputer**);
using EnableLockingFn = void(__cdecl*)(BOOL);

HMODULE microsoft_xg() {
    static const HMODULE module = [] {
        HMODULE xg = GetModuleHandleW(L"xg_xs.dll");
        if (!xg) xg = LoadLibraryW(L"xg_xs.dll");
        const bool microsoft = xg && GetProcAddress(xg, "XGComputeTexture2DLayout");
        bx_log_emit(microsoft ? BX_LOG_INFO : BX_LOG_WARN, "d3d12_xs", "gdk_xg",
                    microsoft ? "GDK XG library loaded: console texture layouts are computed by it"
                              : "GDK XG library not loaded: console textures are sized linearly (bx-cli run stages it "
                                "from the configured GDK)");
        return microsoft ? xg : static_cast<HMODULE>(nullptr);
    }();
    return module;
}

CreateTextureComputerFn create_computer() {
    static const CreateTextureComputerFn fn = [] {
        HMODULE xg = microsoft_xg();
        return xg ? reinterpret_cast<CreateTextureComputerFn>(reinterpret_cast<void*>(GetProcAddress(xg, "XGCreateTextureComputer")))
                  : nullptr;
    }();
    return fn;
}

} // namespace

bool bx_gdk_xg_available() { return create_computer() != nullptr; }

bool bx_is_console_texture_layout(const D3D12_RESOURCE_DESC& desc) {
    return desc.Dimension != D3D12_RESOURCE_DIMENSION_BUFFER && desc.Dimension != D3D12_RESOURCE_DIMENSION_UNKNOWN &&
           static_cast<UINT>(desc.Layout) >= 0x100;
}

bool bx_gdk_xg_layout_size(const D3D12_RESOURCE_DESC& desc, uint64_t* size, uint64_t* alignment) {
    const CreateTextureComputerFn create = create_computer();
    if (!create || !bx_is_console_texture_layout(desc)) return false;
    XgComputer* computer = nullptr;
    const HRESULT hr = create(&desc, &computer);
    if (FAILED(hr) || !computer) {
        static std::atomic<int> logged{0};
        if (logged.fetch_add(1) < 8) {
            char detail[160];
            std::snprintf(detail, sizeof(detail), "XGCreateTextureComputer refused %llux%u layout=0x%x format=%d: hr=0x%08lx",
                          static_cast<unsigned long long>(desc.Width), desc.Height, static_cast<UINT>(desc.Layout),
                          static_cast<int>(desc.Format), static_cast<unsigned long>(hr));
            bx_log_emit(BX_LOG_WARN, "d3d12_xs", "gdk_xg", detail);
        }
        return false;
    }
    *size = computer->vtbl->GetResourceSizeBytes(computer);
    *alignment = computer->vtbl->GetResourceBaseAlignmentBytes(computer);
    computer->vtbl->Release(computer);
    return true;
}

UINT bx_texture_element_bytes(DXGI_FORMAT f, bool* block) {
    *block = false;
    switch (f) {
    case DXGI_FORMAT_BC1_TYPELESS: case DXGI_FORMAT_BC1_UNORM: case DXGI_FORMAT_BC1_UNORM_SRGB:
    case DXGI_FORMAT_BC4_TYPELESS: case DXGI_FORMAT_BC4_UNORM: case DXGI_FORMAT_BC4_SNORM:
        *block = true;
        return 8;
    case DXGI_FORMAT_BC2_TYPELESS: case DXGI_FORMAT_BC2_UNORM: case DXGI_FORMAT_BC2_UNORM_SRGB:
    case DXGI_FORMAT_BC3_TYPELESS: case DXGI_FORMAT_BC3_UNORM: case DXGI_FORMAT_BC3_UNORM_SRGB:
    case DXGI_FORMAT_BC5_TYPELESS: case DXGI_FORMAT_BC5_UNORM: case DXGI_FORMAT_BC5_SNORM:
    case DXGI_FORMAT_BC6H_TYPELESS: case DXGI_FORMAT_BC6H_UF16: case DXGI_FORMAT_BC6H_SF16:
    case DXGI_FORMAT_BC7_TYPELESS: case DXGI_FORMAT_BC7_UNORM: case DXGI_FORMAT_BC7_UNORM_SRGB:
        *block = true;
        return 16;
    case DXGI_FORMAT_A8_UNORM: case DXGI_FORMAT_R8_UNORM: case DXGI_FORMAT_R8_UINT: case DXGI_FORMAT_R8_TYPELESS:
        return 1;
    case DXGI_FORMAT_R8G8_UNORM: case DXGI_FORMAT_R8G8_TYPELESS: case DXGI_FORMAT_R16_FLOAT: case DXGI_FORMAT_R16_UNORM:
    case DXGI_FORMAT_R16_TYPELESS:
        return 2;
    case DXGI_FORMAT_R8G8B8A8_TYPELESS: case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8A8_TYPELESS: case DXGI_FORMAT_B8G8R8A8_UNORM: case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
    case DXGI_FORMAT_R32_FLOAT: case DXGI_FORMAT_R32_UINT: case DXGI_FORMAT_R32_TYPELESS:
    case DXGI_FORMAT_R10G10B10A2_UNORM: case DXGI_FORMAT_R10G10B10A2_TYPELESS: case DXGI_FORMAT_R11G11B10_FLOAT:
    case DXGI_FORMAT_R16G16_FLOAT: case DXGI_FORMAT_R16G16_UNORM: case DXGI_FORMAT_R16G16_TYPELESS:
        return 4;
    case DXGI_FORMAT_R16G16B16A16_FLOAT: case DXGI_FORMAT_R16G16B16A16_UNORM: case DXGI_FORMAT_R16G16B16A16_TYPELESS:
    case DXGI_FORMAT_R32G32_FLOAT: case DXGI_FORMAT_R32G32_TYPELESS:
        return 8;
    case DXGI_FORMAT_R32G32B32A32_FLOAT: case DXGI_FORMAT_R32G32B32A32_TYPELESS:
        return 16;
    default:
        return 0;
    }
}

HRESULT bx_gdk_xg_detile(const D3D12_RESOURCE_DESC& desc, const void* tiled, ID3D12Resource* target, UINT* subresources) {
    *subresources = 0;
    const CreateTextureComputerFn create = create_computer();
    bool block = false;
    const UINT element = bx_texture_element_bytes(desc.Format, &block);
    if (!create || !tiled || !target || !element || !bx_is_console_texture_layout(desc) ||
        desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || desc.SampleDesc.Count > 1) {
        return E_NOTIMPL;
    }
    XgComputer* computer = nullptr;
    HRESULT hr = create(&desc, &computer);
    if (FAILED(hr) || !computer) return FAILED(hr) ? hr : E_FAIL;
    const UINT mips = desc.MipLevels ? desc.MipLevels : 1;
    const UINT slices = desc.DepthOrArraySize ? desc.DepthOrArraySize : 1;
    std::vector<uint8_t> linear;
    for (UINT slice = 0; slice < slices && SUCCEEDED(hr); ++slice) {
        for (UINT mip = 0; mip < mips && SUCCEEDED(hr); ++mip) {
            const UINT w = std::max<UINT>(1u, static_cast<UINT>(desc.Width >> mip));
            const UINT h = std::max<UINT>(1u, desc.Height >> mip);
            const UINT cols = block ? (w + 3) / 4 : w, rows = block ? (h + 3) / 4 : h;
            const UINT pitch = cols * element, slice_pitch = pitch * rows;
            linear.resize(slice_pitch);
            const UINT sub = mip + slice * mips;
            hr = computer->vtbl->CopyFromSubresource(computer, linear.data(), 0, sub, 0, tiled, pitch, slice_pitch);
            if (SUCCEEDED(hr)) hr = target->Map(sub, nullptr, nullptr);
            if (SUCCEEDED(hr)) {
                hr = target->WriteToSubresource(sub, nullptr, linear.data(), pitch, slice_pitch);
                target->Unmap(sub, nullptr);
            }
            if (SUCCEEDED(hr)) ++*subresources;
        }
    }
    computer->vtbl->Release(computer);
    return hr;
}

extern "C" void bx_gdk_xg_enable_locking() {
    HMODULE xg = microsoft_xg();
    if (!xg) return;
    auto enable = reinterpret_cast<EnableLockingFn>(reinterpret_cast<void*>(GetProcAddress(xg, "XGEnableExclusiveLocking")));
    if (enable) enable(TRUE);
}
