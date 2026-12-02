/*
 * A stand-in for the GDK's XG library (xg_xs.dll) whose "tiled" layout the test can write by hand.
 * It has the documented shape the shim relies on (GDK xg_xs.h): the exports
 * XGComputeTexture2DLayout (whose presence marks Microsoft's library), XGCreateTextureComputer and
 * XGEnableExclusiveLocking, and a texture computer whose vtable is AddRef, Release,
 * GetResourceLayout, GetResourceSizeBytes, GetResourceBaseAlignmentBytes, GetMipLevelOffsetBytes,
 * GetTexelElementOffsetBytes, GetTexelCoordinate, CopyIntoSubresource, CopyFromSubresource.
 * It is not Microsoft's code and computes no real console layout.
 *
 * Its layout, for 4-byte texels and subresource 0 only: the rows of the texture stored bottom row
 * first, each row Width * 4 bytes with no padding. So texel (x, y) of a W x H texture is at byte
 * ((H - 1 - y) * W + x) * 4. Size = W * H * 4, alignment 0x1000.
 */
#include <windows.h>
#include <d3d12.h>

#include <cstdint>
#include <cstring>

namespace {

struct Computer;
struct Vtbl {
    ULONG(__cdecl* AddRef)(Computer*);
    ULONG(__cdecl* Release)(Computer*);
    HRESULT(__cdecl* GetResourceLayout)(Computer*, void*);
    UINT64 (*GetResourceSizeBytes)(Computer*);
    UINT64 (*GetResourceBaseAlignmentBytes)(Computer*);
    void* GetMipLevelOffsetBytes;
    void* GetTexelElementOffsetBytes;
    void* GetTexelCoordinate;
    void* CopyIntoSubresource;
    HRESULT(__cdecl* CopyFromSubresource)(Computer*, void*, UINT32, UINT32, UINT32, const void*, UINT32, UINT32);
};
struct Computer {
    const Vtbl* vtbl;
    LONG refs;
    UINT width;
    UINT height;
};

LONG g_copies = 0;

ULONG __cdecl add_ref(Computer* c) { return static_cast<ULONG>(InterlockedIncrement(&c->refs)); }
ULONG __cdecl release(Computer* c) {
    const LONG left = InterlockedDecrement(&c->refs);
    if (!left) HeapFree(GetProcessHeap(), 0, c);
    return static_cast<ULONG>(left);
}
HRESULT __cdecl layout(Computer*, void*) { return E_NOTIMPL; }
UINT64 size_bytes(Computer* c) { return static_cast<UINT64>(c->width) * c->height * 4; }
UINT64 alignment_bytes(Computer*) { return 0x1000; }

HRESULT __cdecl copy_from(Computer* c, void* linear, UINT32 plane, UINT32 subresource, UINT32 sample, const void* tiled,
                          UINT32 row_pitch, UINT32) {
    if (!linear || !tiled || plane || subresource || sample || row_pitch < c->width * 4) return E_INVALIDARG;
    const auto* src = static_cast<const uint8_t*>(tiled);
    auto* dst = static_cast<uint8_t*>(linear);
    for (UINT y = 0; y < c->height; ++y) {
        std::memcpy(dst + static_cast<size_t>(y) * row_pitch, src + static_cast<size_t>(c->height - 1 - y) * c->width * 4,
                    static_cast<size_t>(c->width) * 4);
    }
    InterlockedIncrement(&g_copies);
    return S_OK;
}

const Vtbl kVtbl = {add_ref, release, layout, size_bytes, alignment_bytes, nullptr, nullptr, nullptr, nullptr, copy_from};

} // namespace

extern "C" __declspec(dllexport) HRESULT __cdecl XGComputeTexture2DLayout(const void*, void*) { return E_NOTIMPL; }

extern "C" __declspec(dllexport) HRESULT __cdecl XGCreateTextureComputer(const D3D12_RESOURCE_DESC* desc, Computer** out) {
    if (!desc || !out) return E_INVALIDARG;
    auto* c = static_cast<Computer*>(HeapAlloc(GetProcessHeap(), 0, sizeof(Computer)));
    if (!c) return E_OUTOFMEMORY;
    c->vtbl = &kVtbl;
    c->refs = 1;
    c->width = static_cast<UINT>(desc->Width);
    c->height = desc->Height;
    *out = c;
    return S_OK;
}

extern "C" __declspec(dllexport) void __cdecl XGEnableExclusiveLocking(BOOL) {}

// For the test: how many subresources the shim untiled through this library.
extern "C" __declspec(dllexport) LONG __cdecl FakeXGCopies() { return g_copies; }
