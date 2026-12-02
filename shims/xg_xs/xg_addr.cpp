/* gfx10 texture layouts from the vendored AMD addrlib (see third_party/addrlib/README.md).
   Family FAMILY_NV (0x8F), revision 0x28 (Navi 21 range). gbAddrConfig is the pipe/packer
   setting that the local comparison against the console library selected; see kGbAddrConfig. */
#include "xg_addr.h"

#include "addrinterface.h"

#include <cstdlib>
#include <cstring>
#include <mutex>

namespace {

constexpr uint32_t kChipEngine = 0x0000000D;   // CIASICIDGFXENGINE_ARCTICISLAND
constexpr uint32_t kChipFamily = 0x8F;         // FAMILY_NV
constexpr uint32_t kChipRevision = 0x28;       // AMDGPU_NAVI21_RANGE
/* NUM_PIPES=4 (16 pipes), PIPE_INTERLEAVE_SIZE=0, MAX_COMPRESSED_FRAGS=1, NUM_PKRS=4.
   Local comparison, Anaconda: this value matches 64KB_S texel offsets across the sampled
   surface, and 64KB_S_X for x below 32. Higher x of 64KB_S_X still differs. Other
   pipe/packer/interleave values tried on that row did not improve it. BC formats agree
   much more often when XG is given element coordinates than pixel coordinates; the
   remaining misses are the same high-x gap. */
constexpr uint32_t kGbAddrConfig = 0x444;

std::recursive_mutex g_mu;
bool g_locking = true;

void* ADDR_API alloc_sys(const ADDR_ALLOCSYSMEM_INPUT* in) {
    return in ? std::malloc(in->sizeInBytes) : nullptr;
}
ADDR_E_RETURNCODE ADDR_API free_sys(const ADDR_FREESYSMEM_INPUT* in) {
    if (in) std::free(in->pVirtAddr);
    return ADDR_OK;
}

ADDR_HANDLE lib() {
    static ADDR_HANDLE handle = [] {
        ADDR_CREATE_INPUT in{};
        ADDR_CREATE_OUTPUT out{};
        in.size = sizeof(in);
        out.size = sizeof(out);
        in.chipEngine = kChipEngine;
        in.chipFamily = kChipFamily;
        in.chipRevision = kChipRevision;
        in.createFlags.fillSizeFields = 1;
        in.regValue.gbAddrConfig = kGbAddrConfig;
        in.callbacks.allocSysMem = alloc_sys;
        in.callbacks.freeSysMem = free_sys;
        if (AddrCreate(&in, &out) != ADDR_OK) return static_cast<ADDR_HANDLE>(nullptr);
        return out.hLib;
    }();
    return handle;
}

uint32_t resource_type(uint32_t dimension) {
    if (dimension == 2) return ADDR_RSRC_TEX_1D;
    if (dimension == 4) return ADDR_RSRC_TEX_3D;
    return ADDR_RSRC_TEX_2D;
}

struct PlaneIn {
    uint32_t bytes;
    uint32_t depth;
    uint32_t stencil;
};

bool one_plane(ADDR_HANDLE h, const XgAddrRequest& req, const PlaneIn& plane, XgAddrPlane* out) {
    ADDR2_COMPUTE_SURFACE_INFO_INPUT in{};
    ADDR2_COMPUTE_SURFACE_INFO_OUTPUT info{};
    ADDR2_MIP_INFO mips[15]{};
    in.size = sizeof(in);
    info.size = sizeof(info);
    info.pMipInfo = mips;
    in.swizzleMode = static_cast<AddrSwizzleMode>(req.swizzle);
    in.resourceType = static_cast<AddrResourceType>(resource_type(req.dimension));
    // Sizes in elements: a block-compressed format's element is one block (bpp is the block's
    // bits), so the extent is counted in blocks, not pixels.
    const uint32_t block = req.block ? req.block : 1;
    in.bpp = plane.bytes * 8;
    in.width = static_cast<UINT_32>((req.width + block - 1) / block);
    in.height = req.dimension == 2 ? 1 : (req.height + block - 1) / block;
    in.numSlices = req.dimension == 4 ? req.depth_or_array : (req.depth_or_array ? req.depth_or_array : 1);
    if (req.dimension == 2) in.numSlices = 1;
    in.numMipLevels = req.mips ? req.mips : 1;
    in.numSamples = req.samples ? req.samples : 1;
    in.numFrags = in.numSamples;
    in.flags.texture = 1;
    if (plane.depth) in.flags.depth = 1;
    if (plane.stencil) in.flags.stencil = 1;
    if (!plane.depth && !plane.stencil) in.flags.color = 1;
    if (Addr2ComputeSurfaceInfo(h, &in, &info) != ADDR_OK) return false;
    if (info.surfSize == 0 || in.numMipLevels > 15) return false;
    out->bytes = plane.bytes;
    out->size = info.surfSize;
    out->slice_size = info.sliceSize ? info.sliceSize : info.surfSize;
    out->alignment = info.baseAlign ? info.baseAlign : 65536;
    for (uint32_t i = 0; i < in.numMipLevels; ++i) {
        XgAddrMip& m = out->mip[i];
        m.offset = mips[i].offset;
        m.pitch_elements = mips[i].pitch ? mips[i].pitch : info.pitch;
        m.height_elements = mips[i].height ? mips[i].height : info.height;
        m.depth = mips[i].depth ? mips[i].depth : 1;
        m.pitch_pixels = mips[i].pixelPitch ? mips[i].pixelPitch : m.pitch_elements * req.block;
        m.height_pixels = mips[i].pixelHeight ? mips[i].pixelHeight : m.height_elements * req.block;
        const uint32_t slices = in.resourceType == ADDR_RSRC_TEX_3D ? m.depth : in.numSlices;
        m.slice2d = m.pitch_elements * static_cast<uint64_t>(m.height_elements) * plane.bytes;
        m.size = m.slice2d * (slices ? slices : 1);
    }
    return true;
}

void coord_in(const XgAddrLayout& lay, const XgAddrPlane& p, ADDR2_COMPUTE_SURFACE_ADDRFROMCOORD_INPUT* in) {
    in->size = sizeof(*in);
    in->swizzleMode = static_cast<AddrSwizzleMode>(lay.swizzle);
    in->resourceType = static_cast<AddrResourceType>(lay.resource_type);
    in->bpp = p.bytes * 8;
    in->unalignedWidth = lay.width_elements;
    in->unalignedHeight = lay.height_elements ? lay.height_elements : 1;
    in->numSlices = lay.slices;
    in->numMipLevels = lay.mips;
    in->numSamples = lay.samples ? lay.samples : 1;
    in->numFrags = in->numSamples;
    in->pitchInElement = p.mip[0].pitch_elements;
    in->flags.texture = 1;
    if (p.bytes == 1 && lay.planes == 2) in->flags.stencil = 1;
    else if (lay.planes == 2) in->flags.depth = 1;
    else in->flags.color = 1;
}

} // namespace

void xg_addr_set_exclusive_locking(bool enabled) { g_locking = enabled; }

bool xg_addr_compute(const XgAddrRequest& req, XgAddrLayout* out) {
    if (!out) return false;
    *out = {};
    if (req.swizzle == 0 || req.swizzle > 31 || req.bytes == 0 || req.width == 0) return false;
    std::lock_guard<std::recursive_mutex> lock(g_mu);
    (void)g_locking;
    ADDR_HANDLE h = lib();
    if (!h) return false;
    XgAddrLayout lay{};
    lay.swizzle = req.swizzle;
    lay.block = req.block ? req.block : 1;
    lay.mips = req.mips ? req.mips : 1;
    lay.resource_type = resource_type(req.dimension);
    lay.width_elements = static_cast<uint32_t>((req.width + lay.block - 1) / lay.block);
    const uint32_t height = req.dimension == 2 ? 1 : (req.height ? req.height : 1);
    lay.height_elements = (height + lay.block - 1) / lay.block;
    lay.slices = req.dimension == 4 ? (req.depth_or_array ? req.depth_or_array : 1)
                                    : (req.dimension == 2 ? 1 : (req.depth_or_array ? req.depth_or_array : 1));
    lay.samples = req.samples ? req.samples : 1;
    PlaneIn color{req.bytes, req.stencil ? 1u : 0u, 0};
    if (!one_plane(h, req, color, &lay.plane[0])) return false;
    lay.planes = 1;
    uint64_t cursor = lay.plane[0].size;
    if (req.stencil) {
        PlaneIn sten{1, 0, 1};
        if (!one_plane(h, req, sten, &lay.plane[1])) return false;
        const uint64_t align = lay.plane[1].alignment ? lay.plane[1].alignment : 65536;
        cursor = (cursor + align - 1) / align * align;
        lay.plane[1].base_offset = cursor;
        for (uint32_t i = 0; i < lay.mips; ++i) lay.plane[1].mip[i].offset += cursor;
        cursor += lay.plane[1].size;
        lay.planes = 2;
    }
    lay.alignment = lay.plane[0].alignment;
    if (req.alignment > lay.alignment) lay.alignment = req.alignment;
    lay.size = (cursor + lay.alignment - 1) / lay.alignment * lay.alignment;
    lay.ok = true;
    *out = lay;
    return true;
}

uint64_t xg_addr_texel(const XgAddrLayout& lay, uint32_t plane, uint32_t mip, uint64_t x, uint32_t y, uint32_t z,
                       uint32_t sample, uint32_t* bit) {
    if (bit) *bit = 0;
    if (!lay.ok || plane >= lay.planes || mip >= lay.mips) return 0;
    const XgAddrPlane& p = lay.plane[plane];
    const uint32_t block = lay.block ? lay.block : 1;
    ADDR2_COMPUTE_SURFACE_ADDRFROMCOORD_INPUT in{};
    ADDR2_COMPUTE_SURFACE_ADDRFROMCOORD_OUTPUT out{};
    out.size = sizeof(out);
    coord_in(lay, p, &in);
    in.x = static_cast<UINT_32>(x / block);
    in.y = y / block;
    in.slice = z;
    in.sample = sample;
    in.mipId = mip;
    std::lock_guard<std::recursive_mutex> lock(g_mu);
    ADDR_HANDLE h = lib();
    if (!h || Addr2ComputeSurfaceAddrFromCoord(h, &in, &out) != ADDR_OK) return 0;
    if (bit) *bit = out.bitPosition;
    return p.base_offset + out.addr;
}

bool xg_addr_coord(const XgAddrLayout& lay, uint64_t offset, uint32_t* plane, uint32_t* mip, uint64_t* x, uint32_t* y,
                   uint32_t* z, uint32_t* sample) {
    if (!lay.ok) return false;
    // addrlib's tiled coordinate-from-address is not implemented. Walk the elements; each one is
    // checked with the same address function the forward query uses.
    const uint32_t block = lay.block ? lay.block : 1;
    for (uint32_t pi = 0; pi < lay.planes; ++pi) {
        const XgAddrPlane& p = lay.plane[pi];
        if (offset < p.base_offset || offset >= p.base_offset + p.size) continue;
        for (uint32_t mi = 0; mi < lay.mips; ++mi) {
            const uint32_t mw = lay.width_elements >> mi ? lay.width_elements >> mi : 1;
            const uint32_t mh = lay.height_elements >> mi ? lay.height_elements >> mi : 1;
            const uint32_t md = lay.resource_type == ADDR_RSRC_TEX_3D ? (lay.slices >> mi ? lay.slices >> mi : 1) : lay.slices;
            for (uint32_t zc = 0; zc < md; ++zc) {
                for (uint32_t yc = 0; yc < mh; ++yc) {
                    for (uint32_t xc = 0; xc < mw; ++xc) {
                        uint32_t bit = 0;
                        const uint64_t at = xg_addr_texel(lay, pi, mi, static_cast<uint64_t>(xc) * block, yc * block, zc, 0, &bit);
                        if (at != offset) continue;
                        if (plane) *plane = pi;
                        if (mip) *mip = mi;
                        if (x) *x = static_cast<uint64_t>(xc) * block;
                        if (y) *y = yc * block;
                        if (z) *z = zc;
                        if (sample) *sample = 0;
                        return true;
                    }
                }
            }
        }
    }
    return false;
}
