#pragma once
/*
 * Console graphics pipelines translated at first draw (#720). See console_pipelines.cpp.
 */
#include <windows.h>
#include <d3d12.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

/* True when BX_CONSOLE_SHADERS=1 (opt-in while the draw path is being completed). */
bool bx_console_shaders_enabled();

/* CreateRootSignature on the host device. With console shaders enabled the root signature is
   widened with the register spaces translated shaders use; if the host refuses the widened form,
   the title's own is created and that is logged. `*ppv` is the host object (not wrapped). */
HRESULT bx_console_create_root_signature(ID3D12Device* device, UINT node_mask, const void* blob, SIZE_T size, REFIID riid,
                                         void** ppv);

/* A stream pipeline the shader gate refused, kept to be translated when it is first drawn. */
struct BxConsolePipeline;

/* `stream` is the host form of the title's stream (root signature unwrapped, topology type
   converted) with the title's shader stages still in it. Returns nullptr when console shaders
   are disabled or the pipeline is not a plain vertex/pixel pair. */
std::shared_ptr<BxConsolePipeline> bx_console_pipeline_create(ID3D12Device* device, const std::vector<uint8_t>& stream,
                                                              const std::vector<size_t>& stage_offsets,
                                                              const std::vector<const char*>& stage_names, size_t root_offset);

/* The host pipeline for a draw on `list` with its bound render targets: translated, compiled and
   created on first use. nullptr when the pipeline cannot be translated or created (logged); the
   draw is then skipped by the caller. */
ID3D12PipelineState* bx_console_pipeline_for_draw(BxConsolePipeline* pipeline, ID3D12GraphicsCommandList* list);

/* Render-target bookkeeping (host handles), so a host pipeline matches the bound formats. */
void bx_console_rtv_created(SIZE_T host_cpu, DXGI_FORMAT format);
void bx_console_dsv_created(SIZE_T host_cpu, DXGI_FORMAT format);
void bx_console_list_targets(ID3D12GraphicsCommandList* list, UINT count, const D3D12_CPU_DESCRIPTOR_HANDLE* host_rtvs,
                             BOOL single_range, const D3D12_CPU_DESCRIPTOR_HANDLE* host_dsv);
void bx_console_list_forget(ID3D12GraphicsCommandList* list);
