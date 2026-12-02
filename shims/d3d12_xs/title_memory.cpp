#include "title_memory.h"

#include <windows.h>

#include "bx_xmem_internal.h"

namespace {

bool allows(DWORD protect, bool write) {
    if (protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
    if (!write) return true;
    constexpr DWORD kWritable = PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    return (protect & kWritable) != 0;
}

// The end of the present stretch that starts at `address`, or `address` if none.
uint64_t present_end(uint64_t address, bool write) {
    MEMORY_BASIC_INFORMATION region{};
    if (!VirtualQuery(reinterpret_cast<void*>(static_cast<uintptr_t>(address)), &region, sizeof(region))) return address;
    if (region.State == MEM_COMMIT) {
        return allows(region.Protect, write) ? reinterpret_cast<uint64_t>(region.BaseAddress) + region.RegionSize
                                             : address;
    }
    // Not committed: an xmem page that is mapped but not touched yet is present all the same.
    bx_xmem_region_info_t page{};
    if (region.State != MEM_RESERVE || !bx_xmem_query_region(address, &page) || !page.size_bytes ||
        !allows(page.protect_flags, write)) {
        return address;
    }
    return page.base_va + page.size_bytes;
}

} // namespace

bool bx_title_memory_present(uint64_t address, uint64_t size, bool write) {
    if (!address) return false;
    const uint64_t end = address + size;
    for (uint64_t cursor = address; cursor < end;) {
        const uint64_t next = present_end(cursor, write);
        if (next <= cursor) return false;
        cursor = next;
    }
    return true;
}

uint64_t bx_title_memory_readable_extent(uint64_t address, uint64_t limit) {
    // The stretch that holds `address` only, as with VirtualQuery's region before: one committed
    // region, or one xmem page.
    const uint64_t end = address ? present_end(address, false) : 0;
    if (end <= address) return 0;
    return end - address < limit ? end - address : limit;
}
