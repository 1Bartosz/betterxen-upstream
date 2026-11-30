/*
 * XCRDAPI.dll stores into a title's memory on worker threads while the title remaps neighbouring
 * pages of the same XMemMapPhysicalPages window (handoff #668: an access violation in
 * XCRDAPI.dll, writing to memory that is not mapped). Windows and Wine cannot replace a mapped
 * view in one step, so XCRDAPI.dll brackets its stores with xmem.dll's remap guard
 * (bx_xmem_remap_guard_enter / _leave) and the remapping calls wait for it. Memory requests that
 * span the window are queued while the window is remapped over and over; without the guard a
 * store lands in a gap and the process dies in an access violation. Three request shapes, each
 * for about 2 s:
 *   1. memory to memory into the window (public DirectStorage interface): stores;
 *   2. a zlib stream inflated into the window for about 4 s (BetterXen's request interface):
 *      stores and back-reference loads by the inflater;
 *   3. memory to memory out of the window into private memory: loads, which fault in the gap
 *      like stores.
 * The zlib stream is built here by hand (RFC 1950/1951, fixed Huffman codes), so the expected
 * output does not come from the code under test.
 */
#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "dstorage_mingw.h"
#include "synthetic_storage.h"

extern "C" {
PVOID WINAPI XMemVirtualAlloc(PVOID, SIZE_T, DWORD, uint64_t, DWORD);
BOOL WINAPI XMemAllocatePhysicalPages(uint64_t, PULONG_PTR, PULONG_PTR);
PVOID WINAPI XMemMapPhysicalPages(PVOID, ULONG_PTR, PULONG_PTR);
}

namespace {

constexpr SIZE_T kPage = 64 * 1024;
constexpr UINT32 kSlots = 4;                       // one request spans four 64 KB slots
constexpr UINT32 kRequestBytes = kSlots * kPage;
constexpr DWORD kMem64KPages = 0x20400000;
constexpr uint64_t kXMemCpu = 0x1;
constexpr uint64_t kXMemMappable = 0x20;

#define CHECK(condition)                                                                   \
    do {                                                                                   \
        if (!(condition)) {                                                                \
            std::fprintf(stderr, "xcrdapi remap guard:%d: %s (Win32 error %lu)\n", __LINE__, \
                         #condition, static_cast<unsigned long>(GetLastError()));          \
            return 1;                                                                      \
        }                                                                                  \
    } while (false)

template <class Interface>
struct Com {
    Interface* value = nullptr;
    ~Com() {
        if (value) value->Release();
    }
    Interface* operator->() const { return value; }
    void** out() { return reinterpret_cast<void**>(&value); }
};

// RFC 1950 stream for `count` copies of `byte`: one fixed-Huffman deflate block (RFC 1951
// 3.2.6) holding the byte as a literal, then copies of distance 1 (length 258, and one shorter
// copy for the rest), then end of block; adler-32 at the end.
class BitWriter {
public:
    std::vector<unsigned char> bytes;
    void bits(uint32_t value, int n) {   // LSB first, as deflate packs header and extra bits
        for (int i = 0; i < n; ++i) put((value >> i) & 1u);
    }
    void code(uint32_t value, int n) {   // Huffman codes are packed most significant bit first
        for (int i = n - 1; i >= 0; --i) put((value >> i) & 1u);
    }

private:
    void put(uint32_t bit) {
        if (used_ == 0) bytes.push_back(0);
        bytes.back() |= static_cast<unsigned char>(bit << used_);
        used_ = (used_ + 1) & 7;
    }
    int used_ = 0;
};

std::vector<unsigned char> zlib_repeat(unsigned char byte, uint32_t count) {
    BitWriter w;
    w.bits(1, 1);   // BFINAL
    w.bits(1, 2);   // BTYPE = 01, fixed Huffman codes
    w.code(0x30u + byte, 8);   // literals 0-143: 8-bit codes 00110000 + value
    uint32_t left = count - 1;
    while (left) {
        if (left >= 258) {
            w.code(0xC0u + (285 - 280), 8);   // length 258: symbol 285, codes 280-287 are 11000000 + n
            left -= 258;
        } else {
            // Lengths 3..257 below 258 use symbols 257-284 with extra bits; this stream only needs
            // what is left after 258-byte copies, which the test keeps at 15 (symbol 267: lengths
            // 15-16, 1 extra bit).
            if (left != 15) return {};
            w.code(267 - 256, 7);   // symbols 256-279: 7-bit codes 0000000 + (n - 256)
            w.bits(0, 1);           // extra bit: 15 = base 15 + 0
            left = 0;
        }
        w.code(0, 5);   // distance code 0 = distance 1, 5-bit fixed code, no extra bits
    }
    w.code(0, 7);   // end of block: symbol 256
    std::vector<unsigned char> out = {0x78, 0x01};
    out.insert(out.end(), w.bytes.begin(), w.bytes.end());
    uint32_t a = 1, b = 0;
    for (uint32_t i = 0; i < count; ++i) {
        a = (a + byte) % 65521;
        b = (b + a) % 65521;
    }
    const uint32_t adler = (b << 16) | a;
    for (int shift = 24; shift >= 0; shift -= 8) out.push_back(static_cast<unsigned char>(adler >> shift));
    return out;
}

}  // namespace

int main() {
    // Eight pages: four in the window under test, four to swap in and out of it.
    ULONG_PTR count = 8;
    ULONG_PTR pages[8]{};
    CHECK(XMemAllocatePhysicalPages(0, &count, pages) && count == 8);
    auto* base = static_cast<BYTE*>(XMemVirtualAlloc(nullptr, kSlots * kPage, MEM_RESERVE | kMem64KPages,
                                                     kXMemMappable | kXMemCpu, PAGE_READWRITE));
    CHECK(base);
    CHECK(XMemMapPhysicalPages(base, kSlots, pages) == base);

    Com<IDStorageFactory> factory;
    CHECK(DStorageGetFactory(__uuidof(IDStorageFactory), factory.out()) == S_OK && factory.value);
    DSTORAGE_QUEUE_DESC desc{};
    desc.SourceType = DSTORAGE_REQUEST_SOURCE_MEMORY;
    desc.Capacity = DSTORAGE_MIN_QUEUE_CAPACITY;
    desc.Priority = DSTORAGE_PRIORITY_NORMAL;
    Com<IDStorageQueue1> queue;
    CHECK(factory->CreateQueue(&desc, __uuidof(IDStorageQueue1), queue.out()) == S_OK);
    HANDLE done = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    CHECK(done);

    std::vector<unsigned char> source(kRequestBytes, 0xA5);
    DSTORAGE_REQUEST request{};
    request.Options.SourceType = DSTORAGE_REQUEST_SOURCE_MEMORY;
    request.Options.DestinationType = DSTORAGE_REQUEST_DESTINATION_MEMORY;
    request.Source.Memory.Source = source.data();
    request.Source.Memory.Size = kRequestBytes;
    request.Destination.Memory.Buffer = base;
    request.Destination.Memory.Size = kRequestBytes;

    // Slots 1 and 2 of the window are remapped between two page pairs; slots 0 and 3 keep theirs.
    ULONG_PTR swap_a[2] = {pages[1], pages[2]};
    ULONG_PTR swap_b[2] = {pages[5], pages[6]};
    const DWORD start = GetTickCount();
    int batches = 0;
    int remaps = 0;
    while (GetTickCount() - start < 3000) {
        for (int i = 0; i < 4; ++i) queue->EnqueueRequest(&request);
        queue->EnqueueSetEvent(done);
        queue->Submit();
        // Remap under the requests while they run: the title does this between requests.
        for (int i = 0; i < 4; ++i) {
            CHECK(XMemMapPhysicalPages(base + kPage, 2, (remaps & 1) ? swap_b : swap_a) == base + kPage);
            ++remaps;
        }
        CHECK(WaitForSingleObject(done, 10000) == WAIT_OBJECT_0);
        ++batches;
    }
    CHECK(WaitForSingleObject(queue->GetErrorEvent(), 0) == WAIT_TIMEOUT);
    std::printf("stores: batches=%d remaps=%d\n", batches, remaps);
    CHECK(batches > 10 && remaps > 40);

    // 2. zlib streams inflated into the window, through BetterXen's request interface.
    using namespace bx::storage;
    Com<Factory> synthetic;
    CHECK(DStorageGetFactory(factory_iid, synthetic.out()) == S_OK && synthetic.value);
    Com<Queue> zqueue;
    CHECK(synthetic->CreateQueue(64, queue_iid, zqueue.out()) == S_OK && zqueue.value);
    const std::vector<unsigned char> zstream = zlib_repeat(0x5A, kRequestBytes);   // 1 + 1016 * 258 + 15 bytes
    CHECK(!zstream.empty() && zstream.size() < kRequestBytes);
    Request zrequest{nullptr, 0, zstream.data(), base, static_cast<DWORD>(zstream.size()), compression_zlib};
    zrequest.output_size = kRequestBytes;
    // Control: the stream inflates correctly with nothing remapped.
    zqueue->EnqueueRequest(&zrequest);
    zqueue->EnqueueSetEvent(done);
    zqueue->Submit();
    CHECK(WaitForSingleObject(done, 10000) == WAIT_OBJECT_0);
    ErrorRecord zcontrol{};
    zqueue->RetrieveErrorRecord(&zcontrol);
    std::printf("zlib control: failures=%llu hr=0x%08lx first=%02x last=%02x\n",
                static_cast<unsigned long long>(zcontrol.failure_count), static_cast<unsigned long>(zcontrol.first_error),
                base[0], base[kRequestBytes - 1]);
    CHECK(zcontrol.failure_count == 0 && base[0] == 0x5A && base[kPage + 7] == 0x5A && base[kRequestBytes - 1] == 0x5A);
    int zbatches = 0;
    const DWORD zstart = GetTickCount();
    while (GetTickCount() - zstart < 4000) {
        for (int i = 0; i < 4; ++i) zqueue->EnqueueRequest(&zrequest);
        zqueue->EnqueueSetEvent(done);
        zqueue->Submit();
        for (int i = 0; i < 8; ++i) {
            CHECK(XMemMapPhysicalPages(base + kPage, 2, (remaps & 1) ? swap_b : swap_a) == base + kPage);
            ++remaps;
        }
        CHECK(WaitForSingleObject(done, 10000) == WAIT_OBJECT_0);
        ++zbatches;
    }
    ErrorRecord zerr{};
    zqueue->RetrieveErrorRecord(&zerr);
    std::printf("zlib under remap: batches=%d failures=%llu\n", zbatches, static_cast<unsigned long long>(zerr.failure_count));
    if (zerr.failure_count) std::printf("zlib first error hr=0x%08lx count=%llu\n", static_cast<unsigned long>(zerr.first_error), static_cast<unsigned long long>(zerr.failure_count));
    CHECK(zerr.failure_count == 0);
    CHECK(base[0] == 0x5A && base[kRequestBytes - 1] == 0x5A);   // slots 0 and 3 keep their pages
    CHECK(zbatches > 10);

    // 3. The window as the source: loads from title memory into private memory.
    std::vector<unsigned char> sink(kRequestBytes, 0);
    DSTORAGE_REQUEST load{};
    load.Options.SourceType = DSTORAGE_REQUEST_SOURCE_MEMORY;
    load.Options.DestinationType = DSTORAGE_REQUEST_DESTINATION_MEMORY;
    load.Source.Memory.Source = base;
    load.Source.Memory.Size = kRequestBytes;
    load.Destination.Memory.Buffer = sink.data();
    load.Destination.Memory.Size = kRequestBytes;
    int lbatches = 0;
    const DWORD lstart = GetTickCount();
    while (GetTickCount() - lstart < 2000) {
        for (int i = 0; i < 4; ++i) queue->EnqueueRequest(&load);
        queue->EnqueueSetEvent(done);
        queue->Submit();
        for (int i = 0; i < 4; ++i) {
            CHECK(XMemMapPhysicalPages(base + kPage, 2, (remaps & 1) ? swap_b : swap_a) == base + kPage);
            ++remaps;
        }
        CHECK(WaitForSingleObject(done, 10000) == WAIT_OBJECT_0);
        ++lbatches;
    }
    CHECK(WaitForSingleObject(queue->GetErrorEvent(), 0) == WAIT_TIMEOUT);
    CHECK(sink[0] == 0x5A);   // slot 0 still holds the inflated bytes
    std::printf("loads: batches=%d remaps=%d\n", lbatches, remaps);
    CHECK(lbatches > 10);
    CloseHandle(done);
    std::puts("test_xcrdapi_remap_guard: passed");
    return 0;
}
