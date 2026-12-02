#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "xapu_layout.h"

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

    XApuCommandId first{};
    first.type = 3;
    first.streamIndex = 0;
    first.sequence = 10;
    first.options = kXApuSignalOnCompletion;
    first.context = reinterpret_cast<void*>(static_cast<uintptr_t>(0xABCDEF));
    total = 0;
    CHECK(XApuEnqueueCommand(handle, &first, &total) == S_OK && total == 1);
    CHECK(WaitForSingleObject(guard.out.resultReadyEvent, 0) == WAIT_OBJECT_0);
    uint32_t result_total = 0;
    CHECK(XApuGetResultCount(handle, &result_total) == 1 && result_total == 1);

    XApuCommandId second = first;
    second.sequence = 11;
    second.options = 0;
    second.context = reinterpret_cast<void*>(static_cast<uintptr_t>(0x1111));
    CHECK(XApuEnqueueCommand(handle, &second, nullptr) == S_OK);
    CHECK(WaitForSingleObject(guard.out.resultReadyEvent, 0) == WAIT_TIMEOUT);
    CHECK(XApuGetResultCount(handle, &result_total) == 2 && result_total == 2);

    XApuResult got{};
    CHECK(XApuDequeueResult(handle, &got) == S_OK);
    CHECK(got.id.type == first.type && got.id.streamIndex == first.streamIndex && got.id.sequence == first.sequence &&
          got.id.options == first.options && got.id.context == first.context);
    CHECK(got.errorCode == S_OK && got.outputFrameCount == 0 && got.outputData == nullptr && got.inputData == nullptr);
    CHECK(XApuDequeueResult(handle, &got) == S_OK);
    CHECK(got.id.sequence == second.sequence && got.id.context == second.context && got.id.options == 0);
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
    CHECK(XApuEnqueueCommand(handle, &first, &total) == E_HANDLE && total == 0xFFFFFFFFu);
    CHECK(XApuDequeueResult(handle, &got) == E_HANDLE);
    CHECK(XApuGetResultCount(handle, &result_total) == 0 && result_total == 0);
    CHECK(XApuDisconnect(handle) == E_HANDLE);

    std::puts("PASS: xapu signatures");
    return 0;
}
