/*
 * Conformance test: Xbox command-list slots whose arguments are structures (#771).
 *
 * Barrier (slot 146), BeginRenderPass (slot 115), and WriteBufferImmediate (slot 113) used to
 * forward the caller's structures unchanged. Barrier and BeginRenderPass then handed the host
 * Xbox resource objects and title CPU descriptor handles, and WriteBufferImmediate handed it
 * the title GPU address from GetGPUVirtualAddress (slot 11).
 *
 * The host of an Xbox command list is the PC command-list proxy. This test replaces that
 * proxy's Barrier (PC slot 80), BeginRenderPass (PC slot 68), and WriteBufferImmediate
 * (PC slot 66) and reads the arguments the Xbox slot actually passes. A plain forward fails
 * every check: the resource pointers are Xbox objects, the CPU descriptor handle is the title
 * handle, and the write destination is the title address. The fix passes the hosted resources,
 * the host CPU descriptor handle, and the hosted resource's own GPU address (plus byte offset).
 *
 * Slots: device 9 CreateCommandAllocator, 14 CreateDescriptorHeap, 27 CreateCommittedResource,
 * 48 CreateCommandQueueX, 73 CreateCommandListX; descriptor heap 9
 * GetCPUDescriptorHandleForHeapStart; resource 0 QueryInterface, 2 Release, 11
 * GetGPUVirtualAddress (the same index on the hosted PC resource); command list 113
 * WriteBufferImmediate, 115 BeginRenderPass, 146 Barrier.
 */
#include <windows.h>
#include <d3d12.h>

#include <cstdint>
#include <cstdio>
#include <cstring>

extern "C" __declspec(dllimport) HRESULT WINAPI D3D12XboxCreateDevice(PVOID adapter, const void* params, REFIID riid,
                                                                      void** ppv);

namespace {

constexpr int kRelease = 2, kQueryInterface = 0, kGetGpuVa = 11, kHeapGetCpuStart = 9;
constexpr int kDevCreateCommandAllocator = 9, kDevCreateDescriptorHeap = 14, kDevCreateCommittedResource = 27;
constexpr int kDevCreateCommandQueueX = 48, kDevCreateCommandListX = 73;
constexpr int kListWriteBufferImmediate = 113, kListBeginRenderPass = 115, kListBarrier = 146;
constexpr int kHostWriteBufferImmediate = 66, kHostBeginRenderPass = 68, kHostBarrier = 80;
/* Private host-object IID answered by Xbox objects (no AddRef). */
const GUID kHostIid = {0x6b1d5c0e, 0x2f4a, 0x4e0b, {0x9a, 0x57, 0x3c, 0x0e, 0x5d, 0x7b, 0x1a, 0x42}};
constexpr UINT32 kMarker = 0x771A771Au;

int g_checks = 0, g_failed = 0;
#define CHECK(cond, ...)                                                                                     \
    do {                                                                                                     \
        ++g_checks;                                                                                          \
        if (!(cond)) {                                                                                       \
            ++g_failed;                                                                                      \
            std::fprintf(stderr, "FAIL: test_d3d12_forwarder_struct:%d: ", __LINE__);                        \
            std::fprintf(stderr, __VA_ARGS__);                                                               \
            std::fprintf(stderr, "\n");                                                                      \
        }                                                                                                    \
    } while (0)

template <typename Fn>
Fn slot(void* object, int index) {
    return reinterpret_cast<Fn>((*static_cast<void* const* const*>(object))[index]);
}

struct QueueDescX {
    D3D12_COMMAND_LIST_TYPE Type;
    UINT Flags, EngineOrPipeIndex, QueueIndex;
};
struct ListDescX {
    D3D12_COMMAND_LIST_TYPE Type;
    UINT Flags, NodeMask, ResourceBarrierBatchSize;
};

using ReleaseFn = ULONG(STDMETHODCALLTYPE*)(void*);
using QueryFn = HRESULT(STDMETHODCALLTYPE*)(void*, REFIID, void**);
using GpuVaFn = D3D12_GPU_VIRTUAL_ADDRESS(STDMETHODCALLTYPE*)(void*);
using HeapStartFn = D3D12_CPU_DESCRIPTOR_HANDLE(STDMETHODCALLTYPE*)(void*);
using CreateQueueXFn = HRESULT(STDMETHODCALLTYPE*)(void*, const QueueDescX*, REFIID, void**);
using CreateAllocatorFn = HRESULT(STDMETHODCALLTYPE*)(void*, D3D12_COMMAND_LIST_TYPE, REFIID, void**);
using CreateDescriptorHeapFn = HRESULT(STDMETHODCALLTYPE*)(void*, const D3D12_DESCRIPTOR_HEAP_DESC*, REFIID, void**);
using CreateListXFn = HRESULT(STDMETHODCALLTYPE*)(void*, const ListDescX*, void*, void*, REFIID, void**);
using CreateCommittedFn = HRESULT(STDMETHODCALLTYPE*)(void*, const D3D12_HEAP_PROPERTIES*, D3D12_HEAP_FLAGS,
                                                      const D3D12_RESOURCE_DESC*, D3D12_RESOURCE_STATES,
                                                      const D3D12_CLEAR_VALUE*, REFIID, void**);
using BarrierFn = void(STDMETHODCALLTYPE*)(void*, UINT32, const D3D12_BARRIER_GROUP*);
using BeginRenderPassFn = void(STDMETHODCALLTYPE*)(void*, UINT, const D3D12_RENDER_PASS_RENDER_TARGET_DESC*,
                                                   const D3D12_RENDER_PASS_DEPTH_STENCIL_DESC*,
                                                   D3D12_RENDER_PASS_FLAGS);
using WriteFn = void(STDMETHODCALLTYPE*)(void*, UINT, const D3D12_WRITEBUFFERIMMEDIATE_PARAMETER*,
                                         const D3D12_WRITEBUFFERIMMEDIATE_MODE*);

struct SeenBarrier {
    bool called = false;
    UINT32 count = 0;
    D3D12_BARRIER_TYPE types[4] = {};
    void* resource[4] = {};
    UINT n = 0;
};
struct SeenRenderPass {
    bool called = false;
    UINT count = 0;
    SIZE_T cpu_ptr = 0;
    D3D12_RENDER_PASS_ENDING_ACCESS_TYPE ending_type = D3D12_RENDER_PASS_ENDING_ACCESS_TYPE_DISCARD;
    void* resolve_src = nullptr;
    void* resolve_dst = nullptr;
    D3D12_RENDER_PASS_FLAGS flags = D3D12_RENDER_PASS_FLAG_NONE;
};
struct SeenWrite {
    bool called = false;
    UINT count = 0;
    D3D12_GPU_VIRTUAL_ADDRESS dest[4] = {};
    UINT32 value[4] = {};
    const void* modes = nullptr;
};
SeenBarrier g_barrier;
SeenRenderPass g_render_pass;
SeenWrite g_write;

void STDMETHODCALLTYPE hook_barrier(void*, UINT32 count, const D3D12_BARRIER_GROUP* groups) {
    g_barrier.called = true;
    g_barrier.count = count;
    g_barrier.n = 0;
    for (UINT32 i = 0; groups && i < count && g_barrier.n < 4; ++i) {
        g_barrier.types[g_barrier.n] = groups[i].Type;
        void* resource = nullptr;
        if (groups[i].Type == D3D12_BARRIER_TYPE_TEXTURE && groups[i].NumBarriers && groups[i].pTextureBarriers) {
            resource = groups[i].pTextureBarriers[0].pResource;
        } else if (groups[i].Type == D3D12_BARRIER_TYPE_BUFFER && groups[i].NumBarriers && groups[i].pBufferBarriers) {
            resource = groups[i].pBufferBarriers[0].pResource;
        }
        g_barrier.resource[g_barrier.n++] = resource;
    }
}

void STDMETHODCALLTYPE hook_begin_render_pass(void*, UINT count,
                                              const D3D12_RENDER_PASS_RENDER_TARGET_DESC* targets,
                                              const D3D12_RENDER_PASS_DEPTH_STENCIL_DESC*,
                                              D3D12_RENDER_PASS_FLAGS flags) {
    g_render_pass.called = true;
    g_render_pass.count = count;
    g_render_pass.flags = flags;
    if (count && targets) {
        g_render_pass.cpu_ptr = targets[0].cpuDescriptor.ptr;
        g_render_pass.ending_type = targets[0].EndingAccess.Type;
        if (targets[0].EndingAccess.Type == D3D12_RENDER_PASS_ENDING_ACCESS_TYPE_RESOLVE) {
            g_render_pass.resolve_src = targets[0].EndingAccess.Resolve.pSrcResource;
            g_render_pass.resolve_dst = targets[0].EndingAccess.Resolve.pDstResource;
        }
    }
}

void STDMETHODCALLTYPE hook_write(void*, UINT count, const D3D12_WRITEBUFFERIMMEDIATE_PARAMETER* params,
                                  const D3D12_WRITEBUFFERIMMEDIATE_MODE* modes) {
    g_write.called = true;
    g_write.count = count;
    g_write.modes = modes;
    for (UINT i = 0; params && i < count && i < 4; ++i) {
        g_write.dest[i] = params[i].Dest;
        g_write.value[i] = params[i].Value;
    }
}

bool patch_slot(void* object, int index, void* fn, void** previous) {
    auto** vtbl = *reinterpret_cast<void***>(object);
    DWORD old = 0;
    if (!VirtualProtect(vtbl + index, sizeof(void*), PAGE_READWRITE, &old)) return false;
    *previous = vtbl[index];
    vtbl[index] = fn;
    DWORD ignored = 0;
    VirtualProtect(vtbl + index, sizeof(void*), old, &ignored);
    return true;
}

void* host_of(void* xbox) {
    void* host = nullptr;
    if (!xbox) return nullptr;
    if (slot<QueryFn>(xbox, kQueryInterface)(xbox, kHostIid, &host) != S_OK) return nullptr;
    return host;
}

D3D12_RESOURCE_DESC buffer_desc(UINT64 width) {
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = width;
    desc.Height = 1;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    return desc;
}

D3D12_RESOURCE_DESC texture_desc() {
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = 4;
    desc.Height = 4;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    return desc;
}

}  // namespace

int main() {
    alignas(8) unsigned char title_params[80] = {};
    const UINT version = 0x20004;
    std::memcpy(title_params, &version, sizeof(version));
    void* dev = nullptr;
    const HRESULT created = D3D12XboxCreateDevice(nullptr, title_params, __uuidof(ID3D12Device), &dev);
    if (created == E_NOINTERFACE) {
        std::printf("SKIP: test_d3d12_forwarder_struct: host lacks the Xbox-layout device interface (E_NOINTERFACE)\n");
        return 77;
    }
    CHECK(created == S_OK && dev, "Xbox-layout device creation hr=0x%08lx", static_cast<unsigned long>(created));
    if (!dev) return 1;

    const QueueDescX qdesc{D3D12_COMMAND_LIST_TYPE_DIRECT, 0, 0, 0};
    const ListDescX ldesc{D3D12_COMMAND_LIST_TYPE_DIRECT, 0, 0, 0};
    D3D12_DESCRIPTOR_HEAP_DESC rtv_desc{};
    rtv_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    rtv_desc.NumDescriptors = 1;
    void *queue = nullptr, *allocator = nullptr, *list = nullptr, *rtv_heap = nullptr;
    void *texture = nullptr, *resolve_texture = nullptr, *buffer = nullptr;
    slot<CreateQueueXFn>(dev, kDevCreateCommandQueueX)(dev, &qdesc, __uuidof(ID3D12CommandQueue), &queue);
    slot<CreateAllocatorFn>(dev, kDevCreateCommandAllocator)(dev, D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                             __uuidof(ID3D12CommandAllocator), &allocator);
    slot<CreateDescriptorHeapFn>(dev, kDevCreateDescriptorHeap)(dev, &rtv_desc, __uuidof(ID3D12DescriptorHeap),
                                                                &rtv_heap);
    slot<CreateListXFn>(dev, kDevCreateCommandListX)(dev, &ldesc, allocator, nullptr, __uuidof(ID3D12GraphicsCommandList),
                                                     &list);
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    const D3D12_RESOURCE_DESC tex = texture_desc();
    const D3D12_RESOURCE_DESC buf = buffer_desc(256);
    auto committed = slot<CreateCommittedFn>(dev, kDevCreateCommittedResource);
    const HRESULT tex_hr = committed(dev, &heap, D3D12_HEAP_FLAG_NONE, &tex, D3D12_RESOURCE_STATE_COMMON, nullptr,
                                     __uuidof(ID3D12Resource), &texture);
    const HRESULT res_hr = committed(dev, &heap, D3D12_HEAP_FLAG_NONE, &tex, D3D12_RESOURCE_STATE_COMMON, nullptr,
                                     __uuidof(ID3D12Resource), &resolve_texture);
    const HRESULT buf_hr = committed(dev, &heap, D3D12_HEAP_FLAG_NONE, &buf, D3D12_RESOURCE_STATE_COMMON, nullptr,
                                     __uuidof(ID3D12Resource), &buffer);
    CHECK(tex_hr == S_OK && texture, "texture hr=0x%08lx", static_cast<unsigned long>(tex_hr));
    CHECK(res_hr == S_OK && resolve_texture, "resolve texture hr=0x%08lx", static_cast<unsigned long>(res_hr));
    CHECK(buf_hr == S_OK && buffer, "buffer hr=0x%08lx", static_cast<unsigned long>(buf_hr));
    CHECK(queue && allocator && rtv_heap && list, "queue, allocator, RTV heap and command list");
    void* list_host = host_of(list);
    void* rtv_heap_host = host_of(rtv_heap);
    void* texture_host = host_of(texture);
    void* resolve_texture_host = host_of(resolve_texture);
    void* buffer_host = host_of(buffer);
    CHECK(list_host && rtv_heap_host && texture_host && resolve_texture_host && buffer_host, "hosted objects");
    if (!list || !rtv_heap || !texture || !resolve_texture || !buffer || !list_host || !rtv_heap_host ||
        !texture_host || !resolve_texture_host || !buffer_host) {
        std::fprintf(stderr, "FAIL: test_d3d12_forwarder_struct: setup\n");
        return 1;
    }

    const D3D12_GPU_VIRTUAL_ADDRESS title_va = slot<GpuVaFn>(buffer, kGetGpuVa)(buffer);
    const D3D12_GPU_VIRTUAL_ADDRESS host_va = slot<GpuVaFn>(buffer_host, kGetGpuVa)(buffer_host);
    CHECK(title_va != 0 && host_va != 0 && title_va != host_va,
          "title address 0x%llx and host address 0x%llx must differ, or a leaked title address looks translated",
          static_cast<unsigned long long>(title_va), static_cast<unsigned long long>(host_va));

    const D3D12_CPU_DESCRIPTOR_HANDLE title_rtv = slot<HeapStartFn>(rtv_heap, kHeapGetCpuStart)(rtv_heap);
    D3D12_CPU_DESCRIPTOR_HANDLE host_rtv{};
    static_cast<ID3D12DescriptorHeap*>(rtv_heap_host)->GetCPUDescriptorHandleForHeapStart(&host_rtv);
    CHECK(title_rtv.ptr != 0 && host_rtv.ptr != 0, "RTV descriptor handles are non-zero");

    void *previous_barrier = nullptr, *previous_render_pass = nullptr, *previous_write = nullptr;
    const bool patched =
        patch_slot(list_host, kHostBarrier, reinterpret_cast<void*>(hook_barrier), &previous_barrier) &&
        patch_slot(list_host, kHostBeginRenderPass, reinterpret_cast<void*>(hook_begin_render_pass),
                   &previous_render_pass) &&
        patch_slot(list_host, kHostWriteBufferImmediate, reinterpret_cast<void*>(hook_write), &previous_write);
    CHECK(patched, "command-list host vtable is writable");
    if (patched) {
        D3D12_TEXTURE_BARRIER texture_barrier{};
        texture_barrier.pResource = static_cast<ID3D12Resource*>(texture);
        D3D12_BUFFER_BARRIER buffer_barrier{};
        buffer_barrier.pResource = static_cast<ID3D12Resource*>(buffer);
        buffer_barrier.Size = UINT64_MAX;
        D3D12_GLOBAL_BARRIER global{};
        D3D12_BARRIER_GROUP groups[3] = {};
        groups[0].Type = D3D12_BARRIER_TYPE_TEXTURE;
        groups[0].NumBarriers = 1;
        groups[0].pTextureBarriers = &texture_barrier;
        groups[1].Type = D3D12_BARRIER_TYPE_BUFFER;
        groups[1].NumBarriers = 1;
        groups[1].pBufferBarriers = &buffer_barrier;
        groups[2].Type = D3D12_BARRIER_TYPE_GLOBAL;
        groups[2].NumBarriers = 1;
        groups[2].pGlobalBarriers = &global;
        slot<BarrierFn>(list, kListBarrier)(list, 3, groups);
        CHECK(g_barrier.called, "Barrier reaches the host");
        CHECK(g_barrier.count == 3 && g_barrier.n == 3, "Barrier group count %u", g_barrier.count);
        CHECK(g_barrier.types[0] == D3D12_BARRIER_TYPE_TEXTURE && g_barrier.resource[0] == texture_host &&
                  g_barrier.resource[0] != texture,
              "texture barrier resource is the hosted resource, not the Xbox object");
        CHECK(g_barrier.types[1] == D3D12_BARRIER_TYPE_BUFFER && g_barrier.resource[1] == buffer_host &&
                  g_barrier.resource[1] != buffer,
              "buffer barrier resource is the hosted resource, not the Xbox object");
        CHECK(g_barrier.types[2] == D3D12_BARRIER_TYPE_GLOBAL && g_barrier.resource[2] == nullptr,
              "global barrier has no resource");

        D3D12_RENDER_PASS_RENDER_TARGET_DESC rt{};
        rt.cpuDescriptor = title_rtv;
        rt.BeginningAccess.Type = D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE_PRESERVE;
        rt.EndingAccess.Type = D3D12_RENDER_PASS_ENDING_ACCESS_TYPE_RESOLVE;
        rt.EndingAccess.Resolve.pSrcResource = static_cast<ID3D12Resource*>(texture);
        rt.EndingAccess.Resolve.pDstResource = static_cast<ID3D12Resource*>(resolve_texture);
        rt.EndingAccess.Resolve.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        slot<BeginRenderPassFn>(list, kListBeginRenderPass)(list, 1, &rt, nullptr, D3D12_RENDER_PASS_FLAG_NONE);
        CHECK(g_render_pass.called && g_render_pass.count == 1, "BeginRenderPass reaches the host");
        CHECK(g_render_pass.cpu_ptr == host_rtv.ptr,
              "render-pass CPU descriptor handle is the host handle 0x%llx, got 0x%llx",
              static_cast<unsigned long long>(host_rtv.ptr), static_cast<unsigned long long>(g_render_pass.cpu_ptr));
        CHECK(g_render_pass.ending_type == D3D12_RENDER_PASS_ENDING_ACCESS_TYPE_RESOLVE &&
                  g_render_pass.resolve_src == texture_host && g_render_pass.resolve_src != texture &&
                  g_render_pass.resolve_dst == resolve_texture_host && g_render_pass.resolve_dst != resolve_texture,
              "render-pass resolve resources are the hosted resources, not Xbox objects");

        D3D12_WRITEBUFFERIMMEDIATE_PARAMETER params[2] = {};
        params[0].Dest = title_va + 4;
        params[0].Value = kMarker;
        params[1].Dest = 0;
        params[1].Value = 1;
        const D3D12_WRITEBUFFERIMMEDIATE_MODE modes[2] = {D3D12_WRITEBUFFERIMMEDIATE_MODE_MARKER_IN,
                                                          D3D12_WRITEBUFFERIMMEDIATE_MODE_MARKER_OUT};
        slot<WriteFn>(list, kListWriteBufferImmediate)(list, 2, params, modes);
        CHECK(g_write.called, "WriteBufferImmediate reaches the host");
        CHECK(g_write.count == 2, "write count %u", g_write.count);
        CHECK(g_write.dest[0] == host_va + 4 && g_write.dest[0] != title_va + 4,
              "write destination is the host address 0x%llx, got 0x%llx (title was 0x%llx)",
              static_cast<unsigned long long>(host_va + 4), static_cast<unsigned long long>(g_write.dest[0]),
              static_cast<unsigned long long>(title_va + 4));
        CHECK(g_write.value[0] == kMarker && g_write.dest[1] == 0 && g_write.value[1] == 1,
              "write value and the zero destination are preserved");
        CHECK(g_write.modes == modes, "write modes are the caller's array");

        patch_slot(list_host, kHostBarrier, previous_barrier, &previous_barrier);
        patch_slot(list_host, kHostBeginRenderPass, previous_render_pass, &previous_render_pass);
        patch_slot(list_host, kHostWriteBufferImmediate, previous_write, &previous_write);
    }

    void* const objects[] = {buffer, resolve_texture, texture, list, rtv_heap, allocator, queue, dev};
    for (void* object : objects) {
        if (object) slot<ReleaseFn>(object, kRelease)(object);
    }
    std::printf("%s: test_d3d12_forwarder_struct (%d of %d checks passed)\n", g_failed ? "FAIL" : "PASS",
                g_checks - g_failed, g_checks);
    return g_failed ? 1 : 0;
}
