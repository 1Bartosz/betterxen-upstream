/*
 * xapu.dll: the XAPU client API, with the prototypes of the authorized GDK header xapu.h (#777):
 *
 *   XApuConnect(XApuConnectInputParameters* params, XApuConnectOutputParameters* data,
 *       XApuHandle* handle)
 *   XApuDisconnect(XApuHandle)
 *   XApuEnqueueCommand(XApuHandle, XApuCommandId* command, uint32_t* totalCommandCount)
 *   XApuDequeueResult(XApuHandle, XApuResult* commandResult)
 *   XApuGetResultCount(XApuHandle, uint32_t* totalResultCount) -> uint32_t
 *
 * BetterXen does not model the APU device. Connecting still succeeds and is logged with
 * BX_STUB_LOG: a refused connect changes a title's audio init. On success the call writes
 * *handle and XApuConnectOutputParameters — baseData, and resultReadyEvent when
 * XApuConnectOptions::EnableResultReadyEvent is set — and nothing else. baseData is freed
 * and the event is closed on XApuDisconnect. Commands are queued per connection (see
 * command_ring.h) and come back as XApuResult records that carry the same XApuCommandId.
 * A Process command's result also carries that command's inputDataLength, inputData and
 * outputData. outputFrameCount and outputDataLength stay 0, and errorCode is S_OK, because
 * the command was not processed (BX_STUB_LOG). totalCommandCount and totalResultCount
 * advance when their pointers are non-null and do not reset. Hardware processing, the
 * result-ready timer, and pitch conversion are not modelled. The earlier exports took a
 * byte blob plus a size, and XApuConnect wrote its
 * handle through the first argument, which is the input parameter block.
 */
#include <windows.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "bx_log.h"
#include "command_ring.h"

namespace {
bool connect_params_ok(const XApuConnectInputParameters* params) {
    return params->maxStreamCount >= 1 && params->maxStreamCount <= kXApuMaxStreamCount &&
           params->maxQueuedCommandsPerStream >= 1 &&
           params->maxQueuedCommandsPerStream <= kXApuMaxQueuedPerStream && params->baseDataLength > 0;
}
} // namespace

extern "C" {

HRESULT WINAPI XApuConnect(XApuConnectInputParameters* params, XApuConnectOutputParameters* data, XApu** handle) {
    if (!params || !data || !handle) return E_POINTER;
    if (!connect_params_ok(params)) {
        bx_log_emit(BX_LOG_WARN, "xapu", "XApuConnect", "rejected parameters outside the xapu.h limits");
        return E_INVALIDARG;
    }

    void* base = VirtualAlloc(nullptr, params->baseDataLength, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!base) {
        bx_log_emit(BX_LOG_ERROR, "xapu", "XApuConnect", "baseData allocation failed");
        return E_OUTOFMEMORY;
    }
    HANDLE event = nullptr;
    if ((params->options & kXApuEnableResultReadyEvent) != 0) {
        event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!event) {
            const DWORD err = GetLastError();
            VirtualFree(base, 0, MEM_RELEASE);
            bx_log_emit(BX_LOG_ERROR, "xapu", "XApuConnect", "resultReadyEvent creation failed");
            return err ? HRESULT_FROM_WIN32(err) : E_OUTOFMEMORY;
        }
    }

    const uint32_t streams = params->maxStreamCount;
    const uint32_t queued = params->maxQueuedCommandsPerStream;
    const uint32_t capacity = streams * queued;
    auto* pending = new (std::nothrow) uint32_t[streams];
    auto* slots = new (std::nothrow) XApuResult[capacity];
    auto* connection = new (std::nothrow) Connection{};
    if (!pending || !slots || !connection) {
        delete[] pending;
        delete[] slots;
        delete connection;
        if (event) CloseHandle(event);
        VirtualFree(base, 0, MEM_RELEASE);
        bx_log_emit(BX_LOG_ERROR, "xapu", "XApuConnect", "connection allocation failed");
        return E_OUTOFMEMORY;
    }
    std::memset(pending, 0, sizeof(uint32_t) * streams);
    connection->base_data = base;
    connection->result_event = event;
    connection->max_streams = streams;
    connection->max_queued = queued;
    connection->capacity = capacity;
    connection->pending = pending;
    connection->slots = slots;

    uintptr_t id = 0;
    if (const HRESULT hr = publish_connection(connection, &id); FAILED(hr)) {
        release_connection(connection);
        bx_log_emit(BX_LOG_ERROR, "xapu", "XApuConnect", "connection id space exhausted");
        return hr;
    }

    data->baseData = base;
    data->resultReadyEvent = event;
    *handle = reinterpret_cast<XApu*>(id);

    char detail[288];
    std::snprintf(detail, sizeof(detail),
                  "connected without an APU device (commands are queued, not processed): "
                  "process=%u streams=%u queued_per_stream=%u base_bytes=%u event=%s",
                  params->processType, streams, queued, params->baseDataLength, event ? "set" : "null");
    bx_log_emit(BX_LOG_WARN, "xapu", "XApuConnect", detail);
    BX_STUB_LOG("xapu.dll", "XApuConnect");
    return S_OK;
}

HRESULT WINAPI XApuDisconnect(XApu* handle) {
    const HRESULT hr = disconnect_connection(handle);
    if (hr == XAPU_E_PENDING_RESULTS) {
        bx_log_emit(BX_LOG_WARN, "xapu", "XApuDisconnect",
                    "disconnected with results still queued; no APU device is modelled");
    }
    return hr;
}

HRESULT WINAPI XApuEnqueueCommand(XApu* handle, XApuCommandId* command, uint32_t* total_command_count) {
    if (!command) return E_POINTER;
    const HRESULT hr = enqueue_command(handle, command, total_command_count);
    if (hr == S_OK) {
        static std::atomic<int> logged{0};
        if (logged.exchange(1) == 0) {
            BX_STUB_LOG("xapu.dll", "XApuEnqueueCommand");
            bx_log_emit(BX_LOG_WARN, "xapu", "XApuEnqueueCommand",
                        "command queued and not processed; the result echoes the command id and Process buffers, with no decoded PCM");
        }
    }
    return hr;
}

HRESULT WINAPI XApuDequeueResult(XApu* handle, XApuResult* command_result) {
    if (!command_result) return E_POINTER;
    return dequeue_result(handle, command_result);
}

uint32_t WINAPI XApuGetResultCount(XApu* handle, uint32_t* total_result_count) {
    return result_count(handle, total_result_count);
}

} // extern "C"
