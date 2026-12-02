#pragma once

#include "xapu_layout.h"

#include <cstring>
#include <mutex>
#include <new>

namespace {
/*
 * One connection's command queue. A submitted XApuCommandId becomes an
 * XApuResult that carries the same id. A Process command is the 64-byte
 * XApuDecodeConvertCommand: its result also carries that command's
 * inputDataLength, inputData and outputData. outputFrameCount and
 * outputDataLength stay 0, and errorCode stays S_OK, because nothing was
 * decoded. The ring is FIFO, which is the default xapu.h ordering. Capacity is
 * maxStreamCount * maxQueuedCommandsPerStream,
 * and each stream accepts at most maxQueuedCommandsPerStream commands that
 * have not been dequeued yet (XAPU_E_QUEUE_FULL). An empty dequeue is
 * XAPU_E_PENDING_RESULTS. Identifiers are odd and are never reused, so a
 * disconnected handle stays invalid if the allocator reuses the address.
 */
struct Connection {
    uintptr_t id = 0;
    Connection* next = nullptr;
    void* base_data = nullptr;
    HANDLE result_event = nullptr;
    uint32_t max_streams = 0;
    uint32_t max_queued = 0;
    uint32_t total_commands = 0;
    uint32_t total_results = 0;
    uint32_t head = 0;
    uint32_t count = 0;
    uint32_t capacity = 0;
    uint32_t* pending = nullptr;
    XApuResult* slots = nullptr;
};

std::mutex connections_lock;
Connection* connections = nullptr;
uintptr_t next_id = 1;

void release_connection(Connection* c) {
    if (!c) return;
    if (c->base_data) VirtualFree(c->base_data, 0, MEM_RELEASE);
    if (c->result_event) CloseHandle(c->result_event);
    delete[] c->pending;
    delete[] c->slots;
    delete c;
}

Connection* lookup(void* handle) {
    const auto id = reinterpret_cast<uintptr_t>(handle);
    for (Connection* c = connections; c; c = c->next)
        if (c->id == id) return c;
    return nullptr;
}

/* Caller has filled every field except id and next. On failure the caller frees c. */
HRESULT publish_connection(Connection* c, uintptr_t* out_id) {
    std::lock_guard guard(connections_lock);
    if (next_id > UINTPTR_MAX - 2) return E_OUTOFMEMORY;
    c->id = next_id;
    next_id += 2;
    c->next = connections;
    connections = c;
    *out_id = c->id;
    return S_OK;
}

HRESULT enqueue_command(void* handle, const XApuCommandId* command, uint32_t* total) {
    std::lock_guard guard(connections_lock);
    Connection* c = lookup(handle);
    if (!c) return E_HANDLE;
    if (command->streamIndex >= c->max_streams) {
        if (total) *total = c->total_commands;
        return XAPU_E_INVALID_STREAM_INDEX;
    }
    if (c->pending[command->streamIndex] >= c->max_queued || c->count >= c->capacity) {
        if (total) *total = c->total_commands;
        return XAPU_E_QUEUE_FULL;
    }
    XApuResult result{};
    std::memcpy(&result.id, command, sizeof(result.id));
    result.errorCode = S_OK;
    if (command->type == kXApuCommandProcess) {
        XApuDecodeConvertCommand decode{};
        std::memcpy(&decode, command, sizeof(decode));
        result.inputDataLength = decode.inputDataLength;
        result.inputData = decode.inputData;
        result.outputData = decode.outputData;
    }
    const uint32_t slot = (c->head + c->count) % c->capacity;
    std::memcpy(&c->slots[slot], &result, sizeof(result));
    ++c->count;
    ++c->pending[command->streamIndex];
    ++c->total_commands;
    ++c->total_results;
    if (total) *total = c->total_commands;
    if (c->result_event && (command->options & kXApuSignalOnCompletion) != 0) SetEvent(c->result_event);
    return S_OK;
}

HRESULT dequeue_result(void* handle, XApuResult* command_result) {
    std::lock_guard guard(connections_lock);
    Connection* c = lookup(handle);
    if (!c) return E_HANDLE;
    if (c->count == 0) return XAPU_E_PENDING_RESULTS;
    XApuResult result{};
    std::memcpy(&result, &c->slots[c->head], sizeof(result));
    c->head = (c->head + 1) % c->capacity;
    --c->count;
    if (result.id.streamIndex < c->max_streams && c->pending[result.id.streamIndex] > 0)
        --c->pending[result.id.streamIndex];
    std::memcpy(command_result, &result, sizeof(*command_result));
    return S_OK;
}

uint32_t result_count(void* handle, uint32_t* total) {
    std::lock_guard guard(connections_lock);
    Connection* c = lookup(handle);
    if (!c) {
        if (total) *total = 0;
        return 0;
    }
    if (total) *total = c->total_results;
    return c->count;
}

HRESULT disconnect_connection(void* handle) {
    std::lock_guard guard(connections_lock);
    for (Connection** link = &connections; *link; link = &(*link)->next) {
        Connection* c = *link;
        if (c->id != reinterpret_cast<uintptr_t>(handle)) continue;
        *link = c->next;
        const bool pending = c->count > 0;
        release_connection(c);
        return pending ? XAPU_E_PENDING_RESULTS : S_OK;
    }
    return E_HANDLE;
}
} // namespace
