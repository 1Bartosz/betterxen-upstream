/*
 * A stand-in for the GDK's XG library (xg_xs.dll) with answers the test can compute. It has the
 * documented shape the shim relies on (GDK xg_xs.h): the exports XGComputeTexture2DLayout (whose
 * presence marks Microsoft's library), XGCreateTextureComputer and XGEnableExclusiveLocking, and a
 * texture computer whose vtable starts AddRef, Release, GetResourceLayout, GetResourceSizeBytes,
 * GetResourceBaseAlignmentBytes. It is not Microsoft's code and computes no real layout.
 *
 * Its answer for a texture: size = Width * Height * DepthOrArraySize * 16 + (Layout & 0xFF) * 0x1000,
 * alignment = 0x10000 when the layout is 0x109 (a 64 KB mode), otherwise 0x1000.
 */
#include <windows.h>
#include <d3d12.h>

#include <cstdint>

namespace {

struct Computer;
struct Vtbl {
    ULONG(__cdecl* AddRef)(Computer*);
    ULONG(__cdecl* Release)(Computer*);
    HRESULT(__cdecl* GetResourceLayout)(Computer*, void*);
    UINT64 (*GetResourceSizeBytes)(Computer*);
    UINT64 (*GetResourceBaseAlignmentBytes)(Computer*);
};
struct Computer {
    const Vtbl* vtbl;
    LONG refs;
    UINT64 size;
    UINT64 alignment;
};

ULONG __cdecl add_ref(Computer* c) { return static_cast<ULONG>(InterlockedIncrement(&c->refs)); }
ULONG __cdecl release(Computer* c) {
    const LONG left = InterlockedDecrement(&c->refs);
    if (!left) HeapFree(GetProcessHeap(), 0, c);
    return static_cast<ULONG>(left);
}
HRESULT __cdecl layout(Computer*, void*) { return E_NOTIMPL; }
UINT64 size_bytes(Computer* c) { return c->size; }
UINT64 alignment_bytes(Computer* c) { return c->alignment; }
const Vtbl kVtbl = {add_ref, release, layout, size_bytes, alignment_bytes};

LONG g_locking = 0;

} // namespace

extern "C" __declspec(dllexport) HRESULT __cdecl XGComputeTexture2DLayout(const void*, void*) { return E_NOTIMPL; }

extern "C" __declspec(dllexport) HRESULT __cdecl XGCreateTextureComputer(const D3D12_RESOURCE_DESC* desc, Computer** out) {
    if (!desc || !out) return E_INVALIDARG;
    auto* c = static_cast<Computer*>(HeapAlloc(GetProcessHeap(), 0, sizeof(Computer)));
    if (!c) return E_OUTOFMEMORY;
    const UINT layout_value = static_cast<UINT>(desc->Layout);
    c->vtbl = &kVtbl;
    c->refs = 1;
    c->size = desc->Width * desc->Height * desc->DepthOrArraySize * 16ull + (layout_value & 0xFF) * 0x1000ull;
    c->alignment = layout_value == 0x109 ? 0x10000 : 0x1000;
    *out = c;
    return S_OK;
}

extern "C" __declspec(dllexport) void __cdecl XGEnableExclusiveLocking(BOOL enabled) { g_locking = enabled ? 1 : 0; }

// For the test: whether the shim enabled XG's locking.
extern "C" __declspec(dllexport) LONG __cdecl FakeXGLockingEnabled() { return g_locking; }
