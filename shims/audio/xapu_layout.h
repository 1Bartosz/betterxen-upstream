#pragma once

/*
 * Field layout of the xapu.h structures the xapu.dll exports pass through.
 * The shim does not include the GDK header. Names match that header; the
 * pack is 1, as xapu.h packs these structures.
 */
#include <windows.h>

#include <cstddef>
#include <cstdint>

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

struct XApu; /* XApuHandle in xapu.h: an opaque pointer */

/* XApuConnectOptions::EnableResultReadyEvent and XApuCommandOptions::SignalOnCompletion. */
constexpr uint32_t kXApuEnableResultReadyEvent = 8u;
constexpr uint32_t kXApuSignalOnCompletion = 1u;

/* Limits xapu.h states for maxStreamCount and maxQueuedCommandsPerStream. */
constexpr uint32_t kXApuMaxStreamCount = 500u;
constexpr uint32_t kXApuMaxQueuedPerStream = 16u;

/*
 * Error codes named in xapu.h (XAPU_E_QUEUE_FULL, XAPU_E_PENDING_RESULTS,
 * XAPU_E_INVALID_STREAM_INDEX).
 */
#define XAPU_E_QUEUE_FULL MAKE_HRESULT(SEVERITY_ERROR, 0xAC8, 0x1000)
#define XAPU_E_PENDING_RESULTS MAKE_HRESULT(SEVERITY_ERROR, 0xAC8, 0x1001)
#define XAPU_E_INVALID_STREAM_INDEX MAKE_HRESULT(SEVERITY_ERROR, 0xAC8, 0x1003)

static_assert(sizeof(void*) == 8, "xapu handles and baseData are 8-byte pointers");
static_assert(alignof(XApuConnectInputParameters) == 1 && sizeof(XApuConnectInputParameters) == 24,
              "XApuConnectInputParameters");
static_assert(sizeof(XApuConnectOutputParameters) == 16, "XApuConnectOutputParameters");
static_assert(offsetof(XApuCommandId, context) == 16 && sizeof(XApuCommandId) == 24, "XApuCommandId");
static_assert(alignof(XApuResult) == 1 && sizeof(XApuResult) == 80, "XApuResult");
static_assert(offsetof(XApuResult, state) == 24, "XApuResult.state");
static_assert(offsetof(XApuResult, stateData) == 28, "XApuResult.stateData");
static_assert(offsetof(XApuResult, totalExecutionTime) == 36, "XApuResult.totalExecutionTime");
static_assert(offsetof(XApuResult, errorCode) == 44, "XApuResult.errorCode");
static_assert(offsetof(XApuResult, outputFrameCount) == 48, "XApuResult.outputFrameCount");
static_assert(offsetof(XApuResult, outputDataLength) == 52, "XApuResult.outputDataLength");
static_assert(offsetof(XApuResult, outputData) == 56, "XApuResult.outputData");
static_assert(offsetof(XApuResult, currentPitch) == 64, "XApuResult.currentPitch");
static_assert(offsetof(XApuResult, inputDataLength) == 68, "XApuResult.inputDataLength");
static_assert(offsetof(XApuResult, inputData) == 72, "XApuResult.inputData");
static_assert(static_cast<uint32_t>(XAPU_E_QUEUE_FULL) == 0x8AC81000u, "XAPU_E_QUEUE_FULL");
static_assert(static_cast<uint32_t>(XAPU_E_PENDING_RESULTS) == 0x8AC81001u, "XAPU_E_PENDING_RESULTS");
static_assert(static_cast<uint32_t>(XAPU_E_INVALID_STREAM_INDEX) == 0x8AC81003u, "XAPU_E_INVALID_STREAM_INDEX");
