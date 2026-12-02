// Whether title memory can be read or written, for checks made before d3d12_xs copies from or
// into it.
//
// xmem maps a page of an XMEM_MAPPABLE reservation when it is first touched (#754): until then
// the page is still the reservation's placeholder, and VirtualQuery reports it reserved, not
// committed. Any instruction that reads or writes it, d3d12_xs's own copies included, faults into
// xmem's handler, which maps the page and resumes. So a page counts as present when it is
// committed with a fitting protection, or when xmem reports it mapped (bx_xmem_query_region).
// These checks map nothing: the copy that follows maps only what it touches.
#pragma once

#include <cstdint>

// Every byte of [address, address + size) is present and readable (or, with `write`, writable).
bool bx_title_memory_present(uint64_t address, uint64_t size, bool write = false);

// How many bytes from `address` are present and readable, up to `limit`, within the one region
// (or xmem page) that holds `address`.
uint64_t bx_title_memory_readable_extent(uint64_t address, uint64_t limit);
