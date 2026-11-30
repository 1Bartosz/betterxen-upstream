/* Console texture layouts through the GDK's own XG library (see gdk_xg.h).
 *
 * The documented interface (GDK xg_xs.h):
 *   HRESULT XGCreateTextureComputer(const XG_RESOURCE_DESC*, XGTextureAddressComputer**);
 *   XG_RESOURCE_DESC has the field order and sizes of D3D12_RESOURCE_DESC, with
 *   XG12_RESOURCE_MISC_FLAG in place of D3D12_RESOURCE_FLAGS; the title's console flags
 *   (render target, depth, UAV, deny-compression) are those values.
 *   XGTextureAddressComputer vtable: 0 AddRef, 1 Release, 2 GetResourceLayout,
 *   3 GetResourceSizeBytes, 4 GetResourceBaseAlignmentBytes, ...
 *   void XGEnableExclusiveLocking(BOOL), to be called before any computer is created.
 */
#include "gdk_xg.h"

#include "bx_log.h"

#include <atomic>
#include <cstdio>

namespace {

struct XgComputer;
struct XgComputerVtbl {
    ULONG(__cdecl* AddRef)(XgComputer*);
    ULONG(__cdecl* Release)(XgComputer*);
    void* GetResourceLayout;
    UINT64 (*GetResourceSizeBytes)(XgComputer*);
    UINT64 (*GetResourceBaseAlignmentBytes)(XgComputer*);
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

extern "C" void bx_gdk_xg_enable_locking() {
    HMODULE xg = microsoft_xg();
    if (!xg) return;
    auto enable = reinterpret_cast<EnableLockingFn>(reinterpret_cast<void*>(GetProcAddress(xg, "XGEnableExclusiveLocking")));
    if (enable) enable(TRUE);
}
