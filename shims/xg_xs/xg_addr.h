#pragma once
/* gfx10 surface layout through the vendored AMD addrlib. Used when a title asks for one
   swizzle mode. Linear layouts stay in xg_xbox.cpp. */

#include <cstdint>

struct XgAddrRequest {
    uint32_t dimension;          // 2 = 1D, 3 = 2D, 4 = 3D, matching XG_RESOURCE_DIMENSION
    uint32_t block;              // texels per element edge
    uint32_t bytes;              // bytes per element (depth plane when the format has stencil)
    uint32_t stencil;            // 1 when a second 1-byte stencil plane is required
    uint64_t width;              // pixels
    uint32_t height;
    uint32_t depth_or_array;
    uint32_t mips;
    uint32_t samples;
    uint32_t swizzle;            // AddrSwizzleMode / XG_SWIZZLE_MODE value
    uint64_t alignment;          // caller's requested alignment, 0 if none
};

struct XgAddrMip {
    uint64_t offset;             // bytes from the start of slice 0 of this plane
    uint64_t slice2d;            // bytes of one 2D slice of this mip
    uint64_t size;               // bytes of this mip across every slice
    uint32_t pitch_elements;
    uint32_t height_elements;
    uint32_t depth;
    uint32_t pitch_pixels;
    uint32_t height_pixels;
};

struct XgAddrPlane {
    uint32_t bytes;
    uint64_t base_offset;
    uint64_t size;
    uint64_t slice_size;         // one array slice, whole mip chain
    uint64_t alignment;
    XgAddrMip mip[15];
};

struct XgAddrLayout {
    bool ok;
    uint64_t size;
    uint64_t alignment;
    uint32_t mips;
    uint32_t planes;
    uint32_t swizzle;
    uint32_t block;
    uint32_t resource_type;      // AddrResourceType
    uint32_t width_elements;     // mip 0
    uint32_t height_elements;
    uint32_t slices;
    uint32_t samples;
    XgAddrPlane plane[2];
};

/* Fills `out` from addrlib. False when addrlib refuses the description. */
bool xg_addr_compute(const XgAddrRequest& req, XgAddrLayout* out);

/* Byte offset of pixel (x, y). `bit` receives the bit position when it is not null. */
uint64_t xg_addr_texel(const XgAddrLayout& lay, uint32_t plane, uint32_t mip, uint64_t x, uint32_t y, uint32_t z,
                       uint32_t sample, uint32_t* bit);

/* Inverse of xg_addr_texel. Coordinates are pixels. */
bool xg_addr_coord(const XgAddrLayout& lay, uint64_t offset, uint32_t* plane, uint32_t* mip, uint64_t* x, uint32_t* y,
                   uint32_t* z, uint32_t* sample);

/* Records the caller's request. Addrlib calls are serialized either way. */
void xg_addr_set_exclusive_locking(bool enabled);
