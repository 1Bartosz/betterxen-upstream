/*
 * Xbox DirectStorage slots as the authorized GDK header dstorage_xs.h declares them (#769).
 * Expected values come from the header:
 *   IDStorageFactoryX  3 CreateQueue(DSTORAGE_QUEUE_DESC*), 4 OpenFile, 5 CreateStatusArray,
 *                      6 SetCpuAffinity(UINT64) -> HRESULT, 7 SetDebugFlags(UINT32),
 *                      8 SetStagingBufferSize; X1: 9 GetStats(DSTORAGE_STATS*);
 *                      X2: 10 CreateQueue1(DSTORAGE_QUEUE_DESC1*).
 *   IDStorageFileX     3 Close, 4 GetHandle (a new GENERIC_READ handle the caller closes).
 *   IDStorageQueueX    3-11 (... 10 RetrieveErrorRecord, 11 Query(DSTORAGE_QUEUE_INFO*));
 *                      X1: 12 EnqueueSetEvent(HANDLE); X2: 13 Query1(DSTORAGE_QUEUE_INFO1*).
 *   DSTORAGE_PRIORITY  LOW -1 .. REALTIME 2.
 *   IIDs of the factory X/X1/X2 and queue X/X1/X2 interfaces.
 * Also: a zlib stream that holds far more than the destination delivers its first
 * DestinationSize bytes without a buffer for the whole stream.
 */
#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

/* Public DirectStorage error codes (SDK 1.4.0, MIT). */
#include "dstorageerr.h"

extern "C" __declspec(dllimport) HRESULT WINAPI DStorageGetFactory(REFIID riid, void** ppv);

// The interfaces have external linkage: in an anonymous namespace with no class deriving from them
// in this file, GCC may resolve their calls to the pure-virtual stubs.
struct QueueDesc1 {
    UINT64 source_type;
    UINT16 capacity;
    INT8 priority;
    UINT8 pad[5];
    PCSTR name;
    UINT64 options;
};
static_assert(sizeof(QueueDesc1) == 32);

struct Request {
    UINT64 options;
    void* destination;
    UINT64 destination_page_offset;
    UINT32 destination_size;
    UINT32 pad1c;
    const void* source;
    UINT64 file_offset;
    UINT32 source_size;
    UINT32 intermediate_size;
    UINT64 cancellation_tag;
    PCSTR name;
};
static_assert(sizeof(Request) == 0x48);

struct IFileX : IUnknown {
    virtual void STDMETHODCALLTYPE Close() = 0;
    virtual HANDLE STDMETHODCALLTYPE GetHandle() = 0;
};

struct IStatusX : IUnknown {
    virtual bool STDMETHODCALLTYPE IsComplete(UINT32 index) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetHResult(UINT32 index) = 0;
};

struct IQueueX2 : IUnknown {
    virtual void STDMETHODCALLTYPE EnqueueRequest(const Request* request) = 0;
    virtual void STDMETHODCALLTYPE EnqueueStatus(IStatusX* status, UINT32 index) = 0;
    virtual void STDMETHODCALLTYPE EnqueueSignal(void* fence, UINT64 value) = 0;
    virtual void STDMETHODCALLTYPE Submit() = 0;
    virtual void STDMETHODCALLTYPE CancelRequestsWithTag(UINT64 mask, UINT64 value) = 0;
    virtual void STDMETHODCALLTYPE Close() = 0;
    virtual HANDLE STDMETHODCALLTYPE GetErrorEvent() = 0;
    virtual void STDMETHODCALLTYPE RetrieveErrorRecord(void* record) = 0;
    virtual void STDMETHODCALLTYPE Query(void* info) = 0;
    virtual void STDMETHODCALLTYPE EnqueueSetEvent(HANDLE handle) = 0;
    virtual void STDMETHODCALLTYPE Query1(void* info) = 0;
};

struct IFactoryX2 : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE CreateQueue(const void* desc, REFIID riid, void** ppv) = 0;
    virtual HRESULT STDMETHODCALLTYPE OpenFile(const WCHAR* path, REFIID riid, void** ppv) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateStatusArray(UINT32 capacity, PCSTR name, REFIID riid, void** ppv) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetCpuAffinity(UINT64 affinity) = 0;
    virtual void STDMETHODCALLTYPE SetDebugFlags(UINT32 flags) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetStagingBufferSize(UINT32 size) = 0;
    virtual void STDMETHODCALLTYPE GetStats(void* stats) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateQueue1(const QueueDesc1* desc, REFIID riid, void** ppv) = 0;
};

namespace {

// dstorage_xs.h IIDs.
constexpr IID kFactoryX{0xfb3b54ac, 0xbf82, 0x463a, {0xb7, 0x77, 0x73, 0x19, 0x58, 0x37, 0x86, 0x4d}};
constexpr IID kFactoryX1{0xc74c2a5b, 0x1e43, 0x46a5, {0xa2, 0x24, 0x91, 0x16, 0x35, 0x8e, 0x11, 0x18}};
constexpr IID kFactoryX2{0x62959d11, 0xd45f, 0x4884, {0xa0, 0xa3, 0xf7, 0x86, 0x2e, 0xa2, 0x43, 0xae}};
constexpr IID kFileX{0x43704f9f, 0x27c6, 0x4a9f, {0x88, 0x15, 0xd1, 0x65, 0x27, 0x89, 0x4d, 0xf4}};
constexpr IID kStatusX{0xcd66d752, 0x2786, 0x44f7, {0x90, 0x70, 0xe2, 0xa6, 0xfd, 0xad, 0x3f, 0x1b}};
constexpr IID kQueueX{0xa3f6649a, 0x8c2c, 0x4b3a, {0x8b, 0x6e, 0x10, 0x18, 0x6a, 0x04, 0xb9, 0xbc}};
constexpr IID kQueueX1{0x3c02cb0c, 0xc050, 0x4195, {0x99, 0xa1, 0xa1, 0xce, 0x94, 0xba, 0x33, 0xc5}};
constexpr IID kQueueX2{0x3af5c948, 0x6297, 0x426c, {0xbf, 0xfc, 0x8f, 0x18, 0x95, 0x9f, 0xb8, 0x7b}};

// DSTORAGE_REQUEST_OPTIONS: ZlibDecompress bit 0, SourceType bit 22.
constexpr UINT64 kZlib = 1;
constexpr UINT64 kSourceMemory = 1ull << 22;
constexpr HRESULT kInvalidPriority = E_DSTORAGE_INVALID_QUEUE_PRIORITY;

int g_failed = 0;
#define CHECK(cond, ...)                                                             \
    do {                                                                             \
        if (!(cond)) {                                                               \
            ++g_failed;                                                              \
            std::fprintf(stderr, "FAIL: test_xcrdapi_xbox_slots:%d: ", __LINE__);   \
            std::fprintf(stderr, __VA_ARGS__);                                       \
            std::fprintf(stderr, "\n");                                              \
        }                                                                            \
    } while (0)

bool wait_complete(IStatusX* status, UINT32 index) {
    for (int i = 0; i < 1000 && !status->IsComplete(index); ++i) Sleep(5);
    return status->IsComplete(index);
}

// RFC 1950/1951 by hand: one fixed-Huffman block holding a literal 0 and `matches` copies of
// (length 258, distance 1), so the stream expands to 1 + 258 * matches zero bytes.
struct BitWriter {
    std::vector<uint8_t> bytes;
    uint32_t buffer = 0;
    int count = 0;
    void bits(uint32_t value, int n) {   // least significant bit first
        for (int i = 0; i < n; ++i) {
            buffer |= ((value >> i) & 1u) << count;
            if (++count == 8) {
                bytes.push_back(static_cast<uint8_t>(buffer));
                buffer = 0;
                count = 0;
            }
        }
    }
    void huffman(uint32_t code, int n) {   // Huffman codes are packed most significant bit first
        for (int i = n - 1; i >= 0; --i) bits((code >> i) & 1u, 1);
    }
    void flush() {
        if (count) bytes.push_back(static_cast<uint8_t>(buffer));
        buffer = 0;
        count = 0;
    }
};

std::vector<uint8_t> zero_stream(uint32_t matches, size_t* produced) {
    BitWriter w;
    w.bytes = {0x78, 0x01};
    w.bits(1, 1);            // BFINAL
    w.bits(1, 2);            // BTYPE = 01, fixed Huffman
    w.huffman(0x30, 8);      // literal 0: codes 0x30 + value, 8 bits
    for (uint32_t i = 0; i < matches; ++i) {
        w.huffman(0xC0 + (285 - 280), 8);   // length symbol 285 (258, no extra bits)
        w.huffman(0, 5);                    // distance code 0 (distance 1)
    }
    w.huffman(0, 7);         // end of block (256)
    w.flush();
    const uint64_t n = 1 + 258ull * matches;
    const uint32_t adler = (static_cast<uint32_t>(n % 65521u) << 16) | 1u;   // all zeros: a = 1, b = n
    for (int shift = 24; shift >= 0; shift -= 8) w.bytes.push_back(static_cast<uint8_t>(adler >> shift));
    *produced = static_cast<size_t>(n);
    return w.bytes;
}

}  // namespace

int main() {
    // Every factory IID gives the factory.
    IFactoryX2* factory = nullptr;
    for (const IID* iid : {&kFactoryX, &kFactoryX1, &kFactoryX2}) {
        IFactoryX2* f = nullptr;
        const HRESULT hr = DStorageGetFactory(*iid, reinterpret_cast<void**>(&f));
        CHECK(hr == S_OK && f, "DStorageGetFactory(factory IID %08lx) hr=0x%08lx", static_cast<unsigned long>(iid->Data1),
              static_cast<unsigned long>(hr));
        if (f && !factory) factory = f;
        else if (f) f->Release();
    }
    if (!factory) return 1;

    // Slot 6 SetCpuAffinity returns an HRESULT; slot 7 SetDebugFlags; slot 8 SetStagingBufferSize.
    CHECK(factory->SetCpuAffinity(0x3) == S_OK, "SetCpuAffinity must return S_OK");
    factory->SetDebugFlags(0);
    CHECK(factory->SetStagingBufferSize(16u * 1048576u) == S_OK, "SetStagingBufferSize");

    // Slot 9 GetStats writes the 256-byte DSTORAGE_STATS and nothing past it.
    unsigned char stats[256 + 16];
    std::memset(stats, 0xA5, sizeof(stats));
    factory->GetStats(stats);
    bool stats_written = true, tail_kept = true;
    for (size_t i = 0; i < 256; ++i) stats_written = stats_written && stats[i] != 0xA5;
    for (size_t i = 256; i < sizeof(stats); ++i) tail_kept = tail_kept && stats[i] == 0xA5;
    CHECK(stats_written && tail_kept, "GetStats must write exactly 256 bytes");

    // Slot 10 CreateQueue1 checks DSTORAGE_PRIORITY.
    QueueDesc1 desc{};
    desc.source_type = 1;   // memory
    desc.capacity = 128;
    desc.priority = 3;
    desc.name = "slots";
    IQueueX2* queue = nullptr;
    CHECK(factory->CreateQueue1(&desc, kQueueX1, reinterpret_cast<void**>(&queue)) == kInvalidPriority && !queue,
          "priority 3 must fail with E_DSTORAGE_INVALID_QUEUE_PRIORITY");
    desc.priority = -1;
    desc.options = 1;   // AutoSubmitDisabled
    HRESULT hr = factory->CreateQueue1(&desc, kQueueX2, reinterpret_cast<void**>(&queue));
    CHECK(hr == S_OK && queue, "CreateQueue1(priority LOW) hr=0x%08lx", static_cast<unsigned long>(hr));
    if (!queue) return 1;
    for (const IID* iid : {&kQueueX, &kQueueX1, &kQueueX2}) {
        IUnknown* other = nullptr;
        CHECK(queue->QueryInterface(*iid, reinterpret_cast<void**>(&other)) == S_OK && other,
              "queue must answer IID %08lx", static_cast<unsigned long>(iid->Data1));
        if (other) other->Release();
    }

    // Slot 11 Query (DSTORAGE_QUEUE_INFO: a 24-byte DESC, then EmptySlotCount, RequestCountUntilAutoSubmit).
    unsigned char info[32 + 8];
    std::memset(info, 0xA5, sizeof(info));
    queue->Query(info);
    UINT16 capacity = 0, empty = 0;
    INT8 priority = 0;
    PCSTR name = nullptr;
    std::memcpy(&capacity, info + 8, 2);
    std::memcpy(&priority, info + 10, 1);
    std::memcpy(&name, info + 16, 8);
    std::memcpy(&empty, info + 24, 2);
    CHECK(capacity == 128 && priority == -1 && name && std::strcmp(name, "slots") == 0 && empty == 127,
          "Query: capacity=%u priority=%d empty=%u", capacity, priority, empty);
    bool info_tail = true;
    for (size_t i = 32; i < sizeof(info); ++i) info_tail = info_tail && info[i] == 0xA5;
    CHECK(info_tail, "Query must write exactly 32 bytes");
    // Slot 13 Query1 (DSTORAGE_QUEUE_INFO1: a 32-byte DESC1 with Options, then the counts).
    unsigned char info1[40];
    queue->Query1(info1);
    UINT64 options = 0;
    std::memcpy(&options, info1 + 24, 8);
    std::memcpy(&empty, info1 + 32, 2);
    CHECK(options == 1 && empty == 127, "Query1: options=%llu empty=%u", static_cast<unsigned long long>(options), empty);

    // Slot 12 EnqueueSetEvent: the event is set once the commands before it are done.
    static const char kText[] = "event after request";
    char copy[sizeof(kText)] = {};
    Request request{};
    request.options = kSourceMemory;
    request.destination = copy;
    request.destination_size = sizeof(kText);
    request.source = kText;
    request.source_size = sizeof(kText);
    HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    queue->EnqueueRequest(&request);
    queue->EnqueueSetEvent(done);
    CHECK(WaitForSingleObject(done, 0) == WAIT_TIMEOUT, "AutoSubmitDisabled: nothing runs before Submit");
    queue->Submit();
    CHECK(WaitForSingleObject(done, 5000) == WAIT_OBJECT_0, "EnqueueSetEvent must set the event");
    CHECK(std::memcmp(copy, kText, sizeof(kText)) == 0, "the request before the event must be done");
    CloseHandle(done);

    // A zlib stream holding about 8 MiB, read into a 64 KiB destination, delivers its first 64 KiB.
    size_t produced = 0;
    const std::vector<uint8_t> stream = zero_stream(32512, &produced);
    std::vector<uint8_t> destination(65536, 0xCC);
    IStatusX* status = nullptr;
    CHECK(factory->CreateStatusArray(4, "slots", kStatusX, reinterpret_cast<void**>(&status)) == S_OK && status,
          "CreateStatusArray");
    if (status) {
        Request partial{};
        partial.options = kSourceMemory | kZlib;
        partial.destination = destination.data();
        partial.destination_size = static_cast<UINT32>(destination.size());
        partial.source = stream.data();
        partial.source_size = static_cast<UINT32>(stream.size());
        CHECK(stream.size() < destination.size() && produced > 64 * destination.size() + 0x40000,
              "the stream must be smaller than the destination and expand past the old buffer");
        queue->EnqueueRequest(&partial);
        queue->EnqueueStatus(status, 0);
        queue->Submit();
        CHECK(wait_complete(status, 0) && status->GetHResult(0) == S_OK, "partial zlib read hr=0x%08lx",
              static_cast<unsigned long>(status->GetHResult(0)));
        bool zeros = true;
        for (uint8_t b : destination) zeros = zeros && b == 0;
        CHECK(zeros, "the first 64 KiB of the stream must be delivered");
    }

    // Slot 3 CreateQueue takes a 24-byte DSTORAGE_QUEUE_DESC (no Options).
    unsigned char short_desc[24 + 8];
    std::memset(short_desc, 0xEE, sizeof(short_desc));   // bytes past the DESC must not be read as Options
    std::memcpy(short_desc, &desc, 24);
    IQueueX2* plain = nullptr;
    hr = factory->CreateQueue(short_desc, kQueueX, reinterpret_cast<void**>(&plain));
    CHECK(hr == S_OK && plain, "CreateQueue(DSTORAGE_QUEUE_DESC) hr=0x%08lx", static_cast<unsigned long>(hr));
    if (plain) {
        unsigned char plain_info[40];
        plain->Query1(plain_info);
        std::memcpy(&options, plain_info + 24, 8);
        CHECK(options == 0, "a queue from CreateQueue has no Options (got %llu)", static_cast<unsigned long long>(options));
        plain->Close();
        plain->Release();
    }

    // IDStorageFileX slot 4 GetHandle: a new handle the caller closes, valid after the file object.
    WCHAR dir[MAX_PATH], path[MAX_PATH];
    GetTempPathW(MAX_PATH, dir);
    GetTempFileNameW(dir, L"bxs", 0, path);
    HANDLE writer = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD written = 0;
    WriteFile(writer, kText, sizeof(kText), &written, nullptr);
    CloseHandle(writer);
    IFileX* file = nullptr;
    CHECK(factory->OpenFile(path, kFileX, reinterpret_cast<void**>(&file)) == S_OK && file, "OpenFile");
    if (file) {
        HANDLE own = file->GetHandle();
        CHECK(own && own != INVALID_HANDLE_VALUE, "GetHandle must return a handle");
        file->Close();
        file->Release();
        LARGE_INTEGER size{};
        char head[4] = {};
        DWORD got = 0;
        CHECK(own && GetFileSizeEx(own, &size) && size.QuadPart == sizeof(kText), "the handle reports the file size");
        CHECK(own && ReadFile(own, head, sizeof(head), &got, nullptr) && got == sizeof(head) &&
                  std::memcmp(head, kText, sizeof(head)) == 0,
              "the handle reads the file synchronously after the file object is gone");
        if (own && own != INVALID_HANDLE_VALUE) CloseHandle(own);
    }
    DeleteFileW(path);

    if (status) status->Release();
    queue->Close();
    queue->Release();
    factory->Release();
    if (g_failed) {
        std::fprintf(stderr, "FAIL: test_xcrdapi_xbox_slots (%d failed)\n", g_failed);
        return 1;
    }
    std::puts("PASS: test_xcrdapi_xbox_slots");
    return 0;
}
