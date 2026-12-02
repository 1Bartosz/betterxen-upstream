#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

/*
 * Packed layouts of the xapu.h structures this test passes and reads.
 * These declarations belong to the test. A wrong offset in the shim fails
 * the comparisons below.
 */
#pragma pack(push, 1)

struct XApuConnectInputParameters {
    uint32_t processType;
    uint32_t maxStreamCount;
    uint32_t maxQueuedCommandsPerStream;
    uint32_t baseDataLength;
    uint32_t maxFrameCountPerOutput;
    uint32_t options;
};

struct XApuConnectOutputParameters {
    void* baseData;
    HANDLE resultReadyEvent;
};

struct XApuCommandId {
    uint32_t type;
    uint32_t streamIndex;
    uint32_t sequence;
    uint32_t options;
    void* context;
};

struct XApuDecodeConvertCommand {
    XApuCommandId id;
    float pitchRampRate;
    float targetPitch;
    uint32_t firstFrameIndex;
    uint32_t frameCount;
    uint32_t inputDataLength;
    void* inputData;
    uint32_t maxOutputDataLength;
    void* outputData;
};

struct XApuResult {
    XApuCommandId id;
    uint32_t state;
    uint64_t stateData;
    uint64_t totalExecutionTime;
    HRESULT errorCode;
    uint32_t outputFrameCount;
    uint32_t outputDataLength;
    void* outputData;
    float currentPitch;
    uint32_t inputDataLength;
    void* inputData;
};

#pragma pack(pop)

struct XApu;

static_assert(sizeof(void*) == 8, "pointer width");
static_assert(offsetof(XApuConnectInputParameters, processType) == 0, "processType");
static_assert(offsetof(XApuConnectInputParameters, maxStreamCount) == 4, "maxStreamCount");
static_assert(offsetof(XApuConnectInputParameters, maxQueuedCommandsPerStream) == 8, "maxQueuedCommandsPerStream");
static_assert(offsetof(XApuConnectInputParameters, baseDataLength) == 12, "baseDataLength");
static_assert(offsetof(XApuConnectInputParameters, maxFrameCountPerOutput) == 16, "maxFrameCountPerOutput");
static_assert(offsetof(XApuConnectInputParameters, options) == 20, "options");
static_assert(sizeof(XApuConnectInputParameters) == 24, "XApuConnectInputParameters");
static_assert(offsetof(XApuConnectOutputParameters, baseData) == 0, "baseData");
static_assert(offsetof(XApuConnectOutputParameters, resultReadyEvent) == 8, "resultReadyEvent");
static_assert(sizeof(XApuConnectOutputParameters) == 16, "XApuConnectOutputParameters");
static_assert(offsetof(XApuCommandId, type) == 0, "type");
static_assert(offsetof(XApuCommandId, streamIndex) == 4, "streamIndex");
static_assert(offsetof(XApuCommandId, sequence) == 8, "sequence");
static_assert(offsetof(XApuCommandId, options) == 12, "options");
static_assert(offsetof(XApuCommandId, context) == 16, "context");
static_assert(sizeof(XApuCommandId) == 24, "XApuCommandId");
static_assert(offsetof(XApuDecodeConvertCommand, id) == 0, "id");
static_assert(offsetof(XApuDecodeConvertCommand, pitchRampRate) == 24, "pitchRampRate");
static_assert(offsetof(XApuDecodeConvertCommand, targetPitch) == 28, "targetPitch");
static_assert(offsetof(XApuDecodeConvertCommand, firstFrameIndex) == 32, "firstFrameIndex");
static_assert(offsetof(XApuDecodeConvertCommand, frameCount) == 36, "frameCount");
static_assert(offsetof(XApuDecodeConvertCommand, inputDataLength) == 40, "inputDataLength");
static_assert(offsetof(XApuDecodeConvertCommand, inputData) == 44, "inputData");
static_assert(offsetof(XApuDecodeConvertCommand, maxOutputDataLength) == 52, "maxOutputDataLength");
static_assert(offsetof(XApuDecodeConvertCommand, outputData) == 56, "outputData");
static_assert(sizeof(XApuDecodeConvertCommand) == 64, "XApuDecodeConvertCommand");
static_assert(offsetof(XApuResult, id) == 0, "id");
static_assert(offsetof(XApuResult, state) == 24, "state");
static_assert(offsetof(XApuResult, stateData) == 28, "stateData");
static_assert(offsetof(XApuResult, totalExecutionTime) == 36, "totalExecutionTime");
static_assert(offsetof(XApuResult, errorCode) == 44, "errorCode");
static_assert(offsetof(XApuResult, outputFrameCount) == 48, "outputFrameCount");
static_assert(offsetof(XApuResult, outputDataLength) == 52, "outputDataLength");
static_assert(offsetof(XApuResult, outputData) == 56, "outputData");
static_assert(offsetof(XApuResult, currentPitch) == 64, "currentPitch");
static_assert(offsetof(XApuResult, inputDataLength) == 68, "inputDataLength");
static_assert(offsetof(XApuResult, inputData) == 72, "inputData");
static_assert(sizeof(XApuResult) == 80, "XApuResult");

constexpr uint32_t kXApuEnableResultReadyEvent = 8u;
constexpr uint32_t kXApuSignalOnCompletion = 1u;
constexpr uint32_t kXApuCommandProcess = 3u;

#define XAPU_E_QUEUE_FULL MAKE_HRESULT(SEVERITY_ERROR, 0xAC8, 0x1000)
#define XAPU_E_PENDING_RESULTS MAKE_HRESULT(SEVERITY_ERROR, 0xAC8, 0x1001)
#define XAPU_E_INVALID_STREAM_INDEX MAKE_HRESULT(SEVERITY_ERROR, 0xAC8, 0x1003)

static_assert(static_cast<uint32_t>(XAPU_E_QUEUE_FULL) == 0x8AC81000u, "XAPU_E_QUEUE_FULL");
static_assert(static_cast<uint32_t>(XAPU_E_PENDING_RESULTS) == 0x8AC81001u, "XAPU_E_PENDING_RESULTS");
static_assert(static_cast<uint32_t>(XAPU_E_INVALID_STREAM_INDEX) == 0x8AC81003u, "XAPU_E_INVALID_STREAM_INDEX");

extern "C" {
HRESULT WINAPI XApuConnect(XApuConnectInputParameters* params, XApuConnectOutputParameters* data, XApu** handle);
HRESULT WINAPI XApuDisconnect(XApu* handle);
HRESULT WINAPI XApuEnqueueCommand(XApu* handle, XApuCommandId* command, uint32_t* totalCommandCount);
HRESULT WINAPI XApuDequeueResult(XApu* handle, XApuResult* commandResult);
uint32_t WINAPI XApuGetResultCount(XApu* handle, uint32_t* totalResultCount);
}

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

namespace {
struct OutGuard {
    XApuConnectOutputParameters out;
    unsigned char tail[8];
};
static_assert(offsetof(OutGuard, tail) == sizeof(XApuConnectOutputParameters), "guard sits immediately after the output");

XApuConnectInputParameters valid_params() {
    XApuConnectInputParameters params{};
    params.processType = 1;
    params.maxStreamCount = 2;
    params.maxQueuedCommandsPerStream = 2;
    params.baseDataLength = 4096;
    params.maxFrameCountPerOutput = 960;
    params.options = kXApuEnableResultReadyEvent;
    return params;
}

bool unchanged(const void* a, const void* b, size_t n) { return std::memcmp(a, b, n) == 0; }
} // namespace

int main() {
    XApuConnectInputParameters params = valid_params();
    const XApuConnectInputParameters params_snapshot = params;
    OutGuard guard{};
    std::memset(&guard, 0x3C, sizeof(guard));
    const OutGuard guard_snapshot = guard;
    XApu* handle = reinterpret_cast<XApu*>(static_cast<uintptr_t>(0x1111));
    const XApu* handle_snapshot = handle;

    CHECK(XApuConnect(nullptr, &guard.out, &handle) == E_POINTER);
    CHECK(unchanged(&guard, &guard_snapshot, sizeof(guard)) && handle == handle_snapshot);
    CHECK(unchanged(&params, &params_snapshot, sizeof(params)));

    handle = reinterpret_cast<XApu*>(static_cast<uintptr_t>(0x1111));
    CHECK(XApuConnect(&params, nullptr, &handle) == E_POINTER);
    CHECK(handle == handle_snapshot);
    CHECK(unchanged(&params, &params_snapshot, sizeof(params)));

    std::memset(&guard, 0x3C, sizeof(guard));
    const OutGuard guard_again = guard;
    CHECK(XApuConnect(&params, &guard.out, nullptr) == E_POINTER);
    CHECK(unchanged(&guard, &guard_again, sizeof(guard)));
    CHECK(unchanged(&params, &params_snapshot, sizeof(params)));

    params.maxStreamCount = 0;
    std::memset(&guard, 0x3C, sizeof(guard));
    const OutGuard rejected_guard = guard;
    handle = reinterpret_cast<XApu*>(static_cast<uintptr_t>(0x1111));
    CHECK(XApuConnect(&params, &guard.out, &handle) == E_INVALIDARG);
    CHECK(unchanged(&guard, &rejected_guard, sizeof(guard)) && handle == handle_snapshot);
    params = params_snapshot;
    params.baseDataLength = 0;
    CHECK(XApuConnect(&params, &guard.out, &handle) == E_INVALIDARG);
    CHECK(unchanged(&guard, &rejected_guard, sizeof(guard)) && handle == handle_snapshot);
    params = params_snapshot;

    std::memset(&guard, 0x3C, sizeof(guard));
    handle = nullptr;
    CHECK(XApuConnect(&params, &guard.out, &handle) == S_OK);
    CHECK(unchanged(&params, &params_snapshot, sizeof(params)));
    CHECK(handle != nullptr);
    CHECK(guard.out.baseData != nullptr);
    CHECK(reinterpret_cast<uintptr_t>(guard.out.baseData) % 16 == 0);
    CHECK(guard.out.resultReadyEvent != nullptr);
    for (unsigned char byte : guard.tail) CHECK(byte == 0x3C);
    auto* base = static_cast<unsigned char*>(guard.out.baseData);
    base[0] = 0xAB;
    base[params.baseDataLength - 1] = 0xCD;
    CHECK(base[0] == 0xAB && base[params.baseDataLength - 1] == 0xCD);
    CHECK(WaitForSingleObject(guard.out.resultReadyEvent, 0) == WAIT_TIMEOUT);

    uint32_t total = 0xFFFFFFFFu;
    CHECK(XApuEnqueueCommand(handle, nullptr, &total) == E_POINTER && total == 0xFFFFFFFFu);
    XApuResult poisoned{};
    std::memset(&poisoned, 0x5A, sizeof(poisoned));
    const XApuResult poisoned_snapshot = poisoned;
    CHECK(XApuDequeueResult(handle, nullptr) == E_POINTER);
    CHECK(XApuDequeueResult(nullptr, &poisoned) == E_HANDLE);
    CHECK(unchanged(&poisoned, &poisoned_snapshot, sizeof(poisoned)));
    CHECK(XApuDequeueResult(handle, &poisoned) == XAPU_E_PENDING_RESULTS);
    CHECK(unchanged(&poisoned, &poisoned_snapshot, sizeof(poisoned)));

    unsigned char input_a[16]{};
    unsigned char output_a[16]{};
    unsigned char input_b[16]{};
    unsigned char output_b[16]{};
    XApuDecodeConvertCommand first{};
    first.id.type = kXApuCommandProcess;
    first.id.streamIndex = 0;
    first.id.sequence = 10;
    first.id.options = kXApuSignalOnCompletion;
    first.id.context = reinterpret_cast<void*>(static_cast<uintptr_t>(0xABCDEF));
    first.inputDataLength = 32;
    first.inputData = input_a;
    first.outputData = output_a;
    total = 0;
    CHECK(XApuEnqueueCommand(handle, &first.id, &total) == S_OK && total == 1);
    CHECK(WaitForSingleObject(guard.out.resultReadyEvent, 0) == WAIT_OBJECT_0);
    uint32_t result_total = 0;
    CHECK(XApuGetResultCount(handle, &result_total) == 1 && result_total == 1);

    XApuDecodeConvertCommand second = first;
    second.id.sequence = 11;
    second.id.options = 0;
    second.id.context = reinterpret_cast<void*>(static_cast<uintptr_t>(0x1111));
    second.inputDataLength = 64;
    second.inputData = input_b;
    second.outputData = output_b;
    CHECK(XApuEnqueueCommand(handle, &second.id, nullptr) == S_OK);
    CHECK(WaitForSingleObject(guard.out.resultReadyEvent, 0) == WAIT_TIMEOUT);
    CHECK(XApuGetResultCount(handle, &result_total) == 2 && result_total == 2);

    XApuResult got{};
    CHECK(XApuDequeueResult(handle, &got) == S_OK);
    CHECK(got.id.type == first.id.type && got.id.streamIndex == first.id.streamIndex && got.id.sequence == first.id.sequence &&
          got.id.options == first.id.options && got.id.context == first.id.context);
    CHECK(got.errorCode == S_OK && got.outputFrameCount == 0 && got.outputDataLength == 0);
    CHECK(got.inputDataLength == 32 && got.inputData == input_a && got.outputData == output_a);
    CHECK(XApuDequeueResult(handle, &got) == S_OK);
    CHECK(got.id.sequence == second.id.sequence && got.id.context == second.id.context && got.id.options == 0);
    CHECK(got.errorCode == S_OK && got.outputFrameCount == 0 && got.outputDataLength == 0);
    CHECK(got.inputDataLength == 64 && got.inputData == input_b && got.outputData == output_b);
    CHECK(XApuGetResultCount(handle, &result_total) == 0 && result_total == 2);
    CHECK(XApuGetResultCount(handle, nullptr) == 0);

    XApuConnectInputParameters params_b = params_snapshot;
    params_b.options = 0;
    const XApuConnectInputParameters params_b_before = params_b;
    XApuConnectOutputParameters out_b{};
    out_b.baseData = reinterpret_cast<void*>(static_cast<uintptr_t>(1));
    out_b.resultReadyEvent = reinterpret_cast<HANDLE>(static_cast<uintptr_t>(1));
    XApu* peer = reinterpret_cast<XApu*>(static_cast<uintptr_t>(1));
    CHECK(XApuConnect(&params_b, &out_b, &peer) == S_OK);
    CHECK(peer && peer != handle);
    CHECK(out_b.baseData && out_b.baseData != guard.out.baseData);
    CHECK(out_b.resultReadyEvent == nullptr);
    CHECK(unchanged(&params_b, &params_b_before, sizeof(params_b)));
    uint32_t peer_total = 99;
    CHECK(XApuGetResultCount(peer, &peer_total) == 0 && peer_total == 0);
    CHECK(XApuGetResultCount(handle, &result_total) == 0 && result_total == 2);

    XApuCommandId queued{};
    queued.streamIndex = 0;
    queued.sequence = 1;
    uint32_t peer_commands = 0;
    CHECK(XApuEnqueueCommand(peer, &queued, &peer_commands) == S_OK && peer_commands == 1);
    queued.sequence = 2;
    CHECK(XApuEnqueueCommand(peer, &queued, &peer_commands) == S_OK && peer_commands == 2);
    queued.sequence = 3;
    CHECK(XApuEnqueueCommand(peer, &queued, &peer_commands) == XAPU_E_QUEUE_FULL && peer_commands == 2);
    queued.streamIndex = 1;
    queued.sequence = 4;
    CHECK(XApuEnqueueCommand(peer, &queued, &peer_commands) == S_OK && peer_commands == 3);
    queued.streamIndex = 2;
    CHECK(XApuEnqueueCommand(peer, &queued, &peer_commands) == XAPU_E_INVALID_STREAM_INDEX && peer_commands == 3);
    CHECK(XApuGetResultCount(handle, &result_total) == 0 && result_total == 2);
    CHECK(XApuGetResultCount(peer, &peer_total) == 3 && peer_total == 3);

    XApuResult peer_result{};
    CHECK(XApuDequeueResult(peer, &peer_result) == S_OK && peer_result.id.sequence == 1 && peer_result.id.streamIndex == 0);
    CHECK(XApuGetResultCount(handle, nullptr) == 0);

    CHECK(XApuDisconnect(peer) == XAPU_E_PENDING_RESULTS);
    peer_commands = 0xFFFFFFFFu;
    CHECK(XApuEnqueueCommand(peer, &queued, &peer_commands) == E_HANDLE && peer_commands == 0xFFFFFFFFu);
    CHECK(XApuDequeueResult(peer, &peer_result) == E_HANDLE);
    CHECK(XApuDisconnect(peer) == E_HANDLE);

    CHECK(XApuDisconnect(handle) == S_OK);
    total = 0xFFFFFFFFu;
    CHECK(XApuEnqueueCommand(handle, &first.id, &total) == E_HANDLE && total == 0xFFFFFFFFu);
    CHECK(XApuDequeueResult(handle, &got) == E_HANDLE);
    CHECK(XApuGetResultCount(handle, &result_total) == 0 && result_total == 0);
    CHECK(XApuDisconnect(handle) == E_HANDLE);

    std::puts("PASS: xapu signatures");
    return 0;
}
