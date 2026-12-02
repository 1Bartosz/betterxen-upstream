// Swizzle modes computed by the vendored AMD addrlib (#756). Expectations are properties of a
// tiled layout and a copy round trip of data this test writes. Nothing here is a captured
// output of another library.
#include <windows.h>
#include <dxgiformat.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

static int g_checks = 0;
static int g_failures = 0;
static void check(bool ok, const char* what) {
    ++g_checks;
    if (!ok) {
        std::printf("FAIL: test_xg_addrlib: %s\n", what);
        ++g_failures;
    }
}

struct XgResourceDesc {
    uint32_t Dimension;
    UINT64 Alignment;
    UINT64 Width;
    UINT Height;
    UINT16 DepthOrArraySize;
    UINT16 MipLevels;
    uint32_t Format;
    UINT SampleCount;
    UINT SampleQuality;
    uint32_t Layout;
    uint32_t MiscFlags;
};

class Computer {
public:
    virtual ULONG AddRef() = 0;
    virtual ULONG Release() = 0;
    virtual HRESULT GetResourceLayout(void*) = 0;
    virtual UINT64 GetResourceSizeBytes() = 0;
    virtual UINT64 GetResourceBaseAlignmentBytes() = 0;
    virtual UINT64 GetMipLevelOffsetBytes(UINT32 plane, UINT32 mip) = 0;
    virtual UINT64 GetTexelElementOffsetBytes(UINT32 plane, UINT32 mip, UINT64 x, UINT32 y, UINT32 z, UINT32 sample,
                                              UINT32* bit) = 0;
    virtual HRESULT GetTexelCoordinate(UINT64 offset, UINT32* plane, UINT32* mip, UINT64* x, UINT32* y, UINT32* z,
                                       UINT32* sample) = 0;
    virtual HRESULT CopyIntoSubresource(void* base, UINT32 plane, UINT32 sub, const void* linear, UINT32 row_pitch,
                                        UINT32 slice_pitch) = 0;
    virtual HRESULT CopyFromSubresource(void* linear, UINT32 plane, UINT32 sub, UINT32 sample, const void* base,
                                        UINT32 row_pitch, UINT32 slice_pitch) = 0;
};

using CreateFn = HRESULT(WINAPI*)(const XgResourceDesc*, Computer**);

XgResourceDesc tex(uint32_t format, uint64_t w, uint32_t h, uint16_t mips, uint32_t mode) {
    XgResourceDesc d{};
    d.Dimension = 3;
    d.Width = w;
    d.Height = h;
    d.DepthOrArraySize = 1;
    d.MipLevels = mips;
    d.Format = format;
    d.SampleCount = 1;
    d.Layout = 0x100u | mode;
    return d;
}

bool round_trip(Computer* c, uint32_t sub, uint32_t w_el, uint32_t h_el, uint32_t bytes, uint32_t row_pitch) {
    std::vector<uint8_t> src(static_cast<size_t>(h_el) * row_pitch), back(src.size()), mem(c->GetResourceSizeBytes());
    for (uint32_t i = 0; i < src.size(); ++i) src[i] = static_cast<uint8_t>(i * 17u + sub);
    if (c->CopyIntoSubresource(mem.data(), 0, sub, src.data(), row_pitch, row_pitch * h_el) != S_OK) return false;
    if (c->CopyFromSubresource(back.data(), 0, sub, 0, mem.data(), row_pitch, row_pitch * h_el) != S_OK) return false;
    for (uint32_t y = 0; y < h_el; ++y) {
        if (std::memcmp(back.data() + static_cast<size_t>(y) * row_pitch, src.data() + static_cast<size_t>(y) * row_pitch,
                        static_cast<size_t>(w_el) * bytes) != 0) {
            return false;
        }
    }
    return true;
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    HMODULE xg = LoadLibraryA("xg_xs.dll");
    auto create = xg ? reinterpret_cast<CreateFn>(reinterpret_cast<void*>(GetProcAddress(xg, "XGCreateTextureComputer")))
                     : nullptr;
    if (!create) {
        std::printf("FAIL: test_xg_addrlib: xg_xs.dll not loaded\n");
        return 1;
    }

    auto sx = tex(DXGI_FORMAT_R8G8B8A8_UNORM, 256, 128, 1, 25);
    Computer* c = nullptr;
    check(create(&sx, &c) == S_OK && c, "64KB_S_X created");
    if (c) {
        const uint64_t size = c->GetResourceSizeBytes();
        check(size % 65536 == 0 && size >= 65536 && c->GetResourceBaseAlignmentBytes() >= 65536, "64KB_S_X size and alignment");
        UINT32 plane = 9, mip = 9, y = 9, z = 9, sample = 9;
        UINT64 x = 9;
        const uint64_t off = c->GetTexelElementOffsetBytes(0, 0, 3, 5, 0, 0, nullptr);
        check(off < size && off % 4 == 0, "64KB_S_X texel offset is inside the resource and 4-byte aligned");
        check(c->GetTexelCoordinate(off, &plane, &mip, &x, &y, &z, &sample) == S_OK && plane == 0 && mip == 0 && x == 3 &&
                  y == 5 && z == 0,
              "64KB_S_X coordinate inverse");
        check(round_trip(c, 0, 256, 128, 4, 1024), "64KB_S_X copy round trip");
        c->Release();
    }

    auto mips = tex(DXGI_FORMAT_R8G8B8A8_UNORM, 128, 64, 3, 25);
    c = nullptr;
    check(create(&mips, &c) == S_OK && c, "64KB_S_X mip chain created");
    if (c) {
        const uint64_t a = c->GetMipLevelOffsetBytes(0, 0);
        const uint64_t b = c->GetMipLevelOffsetBytes(0, 1);
        const uint64_t e = c->GetMipLevelOffsetBytes(0, 2);
        check(a != b && b != e && e < c->GetResourceSizeBytes(), "mip offsets differ and stay inside the resource");
        check(round_trip(c, 1, 64, 32, 4, 256), "mip 1 copy round trip");
        c->Release();
    }

    auto arr = tex(DXGI_FORMAT_R8_UNORM, 64, 64, 1, 9);
    arr.DepthOrArraySize = 2;
    c = nullptr;
    check(create(&arr, &c) == S_OK && c, "64KB_S array created");
    if (c) {
        std::vector<uint8_t> slice0(64 * 64, 0x11), slice1(64 * 64, 0x22), back0(64 * 64), back1(64 * 64);
        std::vector<uint8_t> mem(c->GetResourceSizeBytes());
        check(c->CopyIntoSubresource(mem.data(), 0, 0, slice0.data(), 64, 64 * 64) == S_OK &&
                  c->CopyIntoSubresource(mem.data(), 0, 1, slice1.data(), 64, 64 * 64) == S_OK,
              "array copies accepted");
        check(c->CopyFromSubresource(back0.data(), 0, 0, 0, mem.data(), 64, 64 * 64) == S_OK && back0 == slice0,
              "array slice 0 round trip");
        check(c->CopyFromSubresource(back1.data(), 0, 1, 0, mem.data(), 64, 64 * 64) == S_OK && back1 == slice1,
              "array slice 1 round trip");
        c->Release();
    }

    auto bc = tex(DXGI_FORMAT_BC1_UNORM, 64, 64, 1, 25);
    c = nullptr;
    check(create(&bc, &c) == S_OK && c, "BC1 64KB_S_X created");
    if (c) {
        const uint64_t base = c->GetTexelElementOffsetBytes(0, 0, 4, 8, 0, 0, nullptr);
        bool shared = true;
        for (uint32_t t = 0; t < 16; ++t) {
            if (c->GetTexelElementOffsetBytes(0, 0, 4 + t % 4, 8 + t / 4, 0, 0, nullptr) != base) shared = false;
        }
        check(shared && base % 8 == 0, "BC1 texels of one block share an 8-byte-aligned offset");
        c->Release();
    }

    // Block-compressed sizes count 4x4 blocks, not pixels (#765 review). Expected values from the
    // block math: 128x128 BC1 is 32x32 blocks of 8 bytes = 8,192 bytes, one 4 KB-tile's worth twice;
    // in 4KB_S that is exactly 8,192. 64x64 BC1 is 16x16 blocks = 2,048 bytes, inside one 4 KB tile.
    // 128x128 BC7 is 32x32 blocks of 16 bytes = 16,384 bytes.
    struct BcCase { uint32_t format; uint64_t w; uint32_t h; uint32_t mode; uint64_t size; const char* what; };
    const BcCase bc_cases[] = {
        {DXGI_FORMAT_BC1_UNORM, 128, 128, 5, 8192, "128x128 BC1 4KB_S = 8,192 bytes"},
        {DXGI_FORMAT_BC1_UNORM, 64, 64, 5, 4096, "64x64 BC1 4KB_S = one 4 KB tile"},
        {DXGI_FORMAT_BC7_UNORM, 128, 128, 5, 16384, "128x128 BC7 4KB_S = 16,384 bytes"},
        {DXGI_FORMAT_BC1_UNORM, 256, 256, 9, 65536, "256x256 BC1 64KB_S = one 64 KB tile"},
    };
    for (const BcCase& k : bc_cases) {
        auto d = tex(k.format, k.w, k.h, 1, k.mode);
        c = nullptr;
        const HRESULT hr = create(&d, &c);
        char what[128];
        std::snprintf(what, sizeof(what), "%s (got %llu)", k.what, c ? static_cast<unsigned long long>(c->GetResourceSizeBytes()) : 0ull);
        check(hr == S_OK && c && c->GetResourceSizeBytes() == k.size, what);
        if (c) c->Release();
    }

    // XG refuses SW_4KB_R_X (0x17) for a 2D colour texture.
    auto rx = tex(DXGI_FORMAT_R8G8B8A8_UNORM, 64, 64, 1, 0x17);
    c = nullptr;
    check(create(&rx, &c) == E_INVALIDARG && !c, "4KB_R_X on a 2D colour texture is refused");

    if (g_failures) {
        std::printf("FAIL: test_xg_addrlib (%d of %d checks failed)\n", g_failures, g_checks);
        return 1;
    }
    std::printf("PASS: test_xg_addrlib (%d checks passed)\n", g_checks);
    return 0;
}
