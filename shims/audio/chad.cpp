/*
 * chad.dll: the XDSP (convolution/DSP hardware) client API, with the prototypes of the authorized
 * GDK header xdspaudio.h (#776):
 *
 *   XDspConnectWithMaximumStreamLimit(float* baseBuffer, uint32_t baseBufferLength,
 *       uint32_t aggregateImpulseResponseInSeconds, uint32_t maximumStreamCount,
 *       uint32_t maximumChannelCount, XDspClientHandle* handle)
 *   XDspDisconnect(XDspClientHandle)
 *   XDspActivate(XDspClientHandle, XDspActivationParameters*, XDspStatus** status,
 *       XDspStreamHandle* streamHandle)
 *   XDspDeactivate(XDspStreamHandle)
 *   XDspSubmitCommand(XDspStreamHandle, XDspCommand*, uint32_t* commandSequence)
 *
 * BetterXen does not model the DSP. Connecting therefore fails with E_NOTIMPL (logged with
 * BX_STUB_LOG) and the client handle is set to NULL, so a caller takes its "no XDSP" path. No
 * client or stream handle can exist, so the calls that take one answer E_HANDLE, set their
 * documented outputs to NULL / 0, and are logged the same way. Nothing else of the caller's memory
 * is written. The earlier exports had a BetterXen-defined shape ((max_streams, out) for connect);
 * called with the documented argument list, connect wrote a NULL to the address given by
 * baseBufferLength.
 */
#include <windows.h>

#include <cstdint>
#include <cstdio>

#include "bx_log.h"

struct XDspClient;   // XDspClientHandle: opaque in the GDK header
struct XDspStream;   // XDspStreamHandle: opaque in the GDK header
struct XDspStatus;   // only ever handed out as NULL here

extern "C" {

HRESULT WINAPI XDspConnectWithMaximumStreamLimit(float* base_buffer, uint32_t base_buffer_length,
                                                 uint32_t aggregate_impulse_response_seconds,
                                                 uint32_t maximum_stream_count, uint32_t maximum_channel_count,
                                                 XDspClient** handle) {
    if (handle) *handle = nullptr;
    char detail[192];
    std::snprintf(detail, sizeof(detail),
                  "refused (no DSP model): base_buffer=%s length=%u impulse_response_s=%u max_streams=%u max_channels=%u",
                  base_buffer ? "set" : "null", base_buffer_length, aggregate_impulse_response_seconds,
                  maximum_stream_count, maximum_channel_count);
    bx_log_emit(BX_LOG_WARN, "chad", "XDspConnectWithMaximumStreamLimit", detail);
    BX_STUB_LOG("chad.dll", "XDspConnectWithMaximumStreamLimit");
    return handle ? E_NOTIMPL : E_POINTER;
}

HRESULT WINAPI XDspDisconnect(XDspClient*) {
    BX_STUB_LOG("chad.dll", "XDspDisconnect");
    return E_HANDLE;
}

HRESULT WINAPI XDspActivate(XDspClient*, const void* /*XDspActivationParameters*/, XDspStatus** status,
                            XDspStream** stream_handle) {
    if (status) *status = nullptr;
    if (stream_handle) *stream_handle = nullptr;
    BX_STUB_LOG("chad.dll", "XDspActivate");
    return E_HANDLE;
}

HRESULT WINAPI XDspDeactivate(XDspStream*) {
    BX_STUB_LOG("chad.dll", "XDspDeactivate");
    return E_HANDLE;
}

HRESULT WINAPI XDspSubmitCommand(XDspStream*, const void* /*XDspCommand*/, uint32_t* command_sequence) {
    if (command_sequence) *command_sequence = 0;
    BX_STUB_LOG("chad.dll", "XDspSubmitCommand");
    return E_HANDLE;
}

} // extern "C"
