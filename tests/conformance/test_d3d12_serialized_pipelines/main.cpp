/*
 * Conformance test for #669: serialized and derived Xbox pipeline-state calls must fail with
 * E_NOTIMPL and log `pipeline_refused` even when BX_NULL_RENDER=1 is active, so a title falls
 * back to creating pipelines from shader containers instead of silently receiving null pipelines.
 *
 * Slot numbers follow the Xbox Series ID3D12Device vtable layout (ADR 0009):
 *   2  = Release
 *   11 = CreateComputePipelineState
 *   55 = CreateDerivedGraphicsPipelineStateX
 *   57 = DeserializeGraphicsPipelineStateX
 *   63 = CreateDerivedComputePipelineStateX
 *   67 = DeserializeComputePipelineStateX
 */
#include <windows.h>
#include <d3d12.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

extern "C" __declspec(dllimport) HRESULT WINAPI D3D12XboxCreateDevice(PVOID adapter, const void* params, REFIID riid,
                                                                      void** ppv);

namespace {

constexpr int kRelease = 2;
constexpr int kDevCreateComputePipelineState = 11;
constexpr int kDevCreateDerivedGraphicsPipelineStateX = 55;
constexpr int kDevDeserializeGraphicsPipelineStateX = 57;
constexpr int kDevCreateDerivedComputePipelineStateX = 63;
constexpr int kDevDeserializeComputePipelineStateX = 67;

int g_checks = 0;
int g_failed = 0;

#define CHECK(cond, ...)                                                                        \
    do {                                                                                        \
        ++g_checks;                                                                             \
        if (!(cond)) {                                                                          \
            ++g_failed;                                                                         \
            std::fprintf(stderr, "FAIL: test_d3d12_serialized_pipelines:%d: ", __LINE__);       \
            std::fprintf(stderr, __VA_ARGS__);                                                  \
            std::fprintf(stderr, "\n");                                                         \
        }                                                                                       \
    } while (0)

template <typename Fn>
Fn slot(void* object, int index) {
    return reinterpret_cast<Fn>((*static_cast<void* const* const*>(object))[index]);
}

using ReleaseFn = ULONG(STDMETHODCALLTYPE*)(void*);
using CreateComputePsoFn = HRESULT(STDMETHODCALLTYPE*)(void*, const D3D12_COMPUTE_PIPELINE_STATE_DESC*, REFIID, void**);
using DeserializePsoFn = HRESULT(STDMETHODCALLTYPE*)(void*, const void*, REFIID, void**);
using CreateDerivedPsoFn = HRESULT(STDMETHODCALLTYPE*)(void*, ID3D12PipelineState*, UINT, const void*, REFIID, void**);

std::string read_log() {
    char path[MAX_PATH];
    const DWORD n = GetEnvironmentVariableA("BX_LOG_FILE", path, sizeof(path));
    if (n == 0 || n >= sizeof(path)) return {};
    std::string text;
    if (FILE* f = std::fopen(path, "rb")) {
        char buffer[4096];
        size_t got;
        while ((got = std::fread(buffer, 1, sizeof(buffer), f)) > 0) text.append(buffer, got);
        std::fclose(f);
    }
    return text;
}

bool log_has_refusal_without_null(const std::string& log, const char* kind) {
    size_t pos = 0;
    while (pos < log.size()) {
        size_t end = log.find('\n', pos);
        if (end == std::string::npos) end = log.size();
        const std::string line = log.substr(pos, end - pos);
        if (line.find("\"event\":\"pipeline_refused\"") != std::string::npos && line.find(kind) != std::string::npos) {
            return line.find("null pipeline returned") == std::string::npos;
        }
        pos = end + 1;
    }
    return false;
}

} // namespace

int main() {
    // Enable null-render mode before any pipeline call so d3d12_xs caches BX_NULL_RENDER=1.
    SetEnvironmentVariableA("BX_NULL_RENDER", "1");

    alignas(8) unsigned char title_params[80] = {};
    const UINT version = 0x20004;
    std::memcpy(title_params, &version, sizeof(version));

    void* dev = nullptr;
    HRESULT hr = D3D12XboxCreateDevice(nullptr, title_params, __uuidof(ID3D12Device), &dev);
    if (hr == E_NOINTERFACE) {
        std::printf("SKIP: test_d3d12_serialized_pipelines: host lacks Xbox-layout device interface (E_NOINTERFACE)\n");
        return 77;
    }
    CHECK(hr == S_OK && dev != nullptr, "Xbox-layout device creation hr=0x%08lx", static_cast<unsigned long>(hr));
    if (!dev) return 1;

    // 1. Control check: a refused shader-container pipeline still becomes a null pipeline when
    //    BX_NULL_RENDER=1, confirming null-render mode is active.
    static const uint8_t kBogusShader[16] = {0x44, 0x58, 0x42, 0x43};
    D3D12_COMPUTE_PIPELINE_STATE_DESC compute_desc{};
    compute_desc.CS.pShaderBytecode = kBogusShader;
    compute_desc.CS.BytecodeLength = sizeof(kBogusShader);
    void* null_pso = nullptr;
    hr = slot<CreateComputePsoFn>(dev, kDevCreateComputePipelineState)(
        dev, &compute_desc, __uuidof(ID3D12PipelineState), &null_pso);
    CHECK(hr == S_OK && null_pso != nullptr,
          "control: refused CreateComputePipelineState returns null pipeline in BX_NULL_RENDER=1 (hr=0x%08lx)",
          static_cast<unsigned long>(hr));

    // 2. Serialized pipeline calls must fail with E_NOTIMPL and clear *ppv even with BX_NULL_RENDER=1.
    auto* sentinel = reinterpret_cast<void*>(static_cast<uintptr_t>(0xDEAD));
    void* out = sentinel;
    hr = slot<DeserializePsoFn>(dev, kDevDeserializeGraphicsPipelineStateX)(
        dev, nullptr, __uuidof(ID3D12PipelineState), &out);
    CHECK(hr == E_NOTIMPL && out == nullptr,
          "DeserializeGraphicsPipelineStateX must fail with E_NOTIMPL and null out (hr=0x%08lx, out=%p)",
          static_cast<unsigned long>(hr), out);
    hr = slot<DeserializePsoFn>(dev, kDevDeserializeGraphicsPipelineStateX)(
        dev, nullptr, __uuidof(ID3D12PipelineState), nullptr);
    CHECK(hr == E_POINTER, "DeserializeGraphicsPipelineStateX(ppv=nullptr) must return E_POINTER (hr=0x%08lx)",
          static_cast<unsigned long>(hr));

    out = sentinel;
    hr = slot<DeserializePsoFn>(dev, kDevDeserializeComputePipelineStateX)(
        dev, nullptr, __uuidof(ID3D12PipelineState), &out);
    CHECK(hr == E_NOTIMPL && out == nullptr,
          "DeserializeComputePipelineStateX must fail with E_NOTIMPL and null out (hr=0x%08lx, out=%p)",
          static_cast<unsigned long>(hr), out);
    hr = slot<DeserializePsoFn>(dev, kDevDeserializeComputePipelineStateX)(
        dev, nullptr, __uuidof(ID3D12PipelineState), nullptr);
    CHECK(hr == E_POINTER, "DeserializeComputePipelineStateX(ppv=nullptr) must return E_POINTER (hr=0x%08lx)",
          static_cast<unsigned long>(hr));

    // 3. Derived pipeline calls must also fail with E_NOTIMPL and clear *ppv (both from a null
    //    pipeline source and from a nullptr source) even with BX_NULL_RENDER=1.
    auto* null_src = static_cast<ID3D12PipelineState*>(null_pso);
    out = sentinel;
    hr = slot<CreateDerivedPsoFn>(dev, kDevCreateDerivedGraphicsPipelineStateX)(
        dev, null_src, 0, nullptr, __uuidof(ID3D12PipelineState), &out);
    CHECK(hr == E_NOTIMPL && out == nullptr,
          "CreateDerivedGraphicsPipelineStateX(null source) must fail with E_NOTIMPL and null out (hr=0x%08lx, out=%p)",
          static_cast<unsigned long>(hr), out);
    out = sentinel;
    hr = slot<CreateDerivedPsoFn>(dev, kDevCreateDerivedGraphicsPipelineStateX)(
        dev, nullptr, 0, nullptr, __uuidof(ID3D12PipelineState), &out);
    CHECK(hr == E_NOTIMPL && out == nullptr,
          "CreateDerivedGraphicsPipelineStateX(nullptr) must fail with E_NOTIMPL and null out (hr=0x%08lx, out=%p)",
          static_cast<unsigned long>(hr), out);
    hr = slot<CreateDerivedPsoFn>(dev, kDevCreateDerivedGraphicsPipelineStateX)(
        dev, null_src, 0, nullptr, __uuidof(ID3D12PipelineState), nullptr);
    CHECK(hr == E_POINTER, "CreateDerivedGraphicsPipelineStateX(ppv=nullptr) must return E_POINTER (hr=0x%08lx)",
          static_cast<unsigned long>(hr));

    out = sentinel;
    hr = slot<CreateDerivedPsoFn>(dev, kDevCreateDerivedComputePipelineStateX)(
        dev, null_src, 0, nullptr, __uuidof(ID3D12PipelineState), &out);
    CHECK(hr == E_NOTIMPL && out == nullptr,
          "CreateDerivedComputePipelineStateX(null source) must fail with E_NOTIMPL and null out (hr=0x%08lx, out=%p)",
          static_cast<unsigned long>(hr), out);
    out = sentinel;
    hr = slot<CreateDerivedPsoFn>(dev, kDevCreateDerivedComputePipelineStateX)(
        dev, nullptr, 0, nullptr, __uuidof(ID3D12PipelineState), &out);
    CHECK(hr == E_NOTIMPL && out == nullptr,
          "CreateDerivedComputePipelineStateX(nullptr) must fail with E_NOTIMPL and null out (hr=0x%08lx, out=%p)",
          static_cast<unsigned long>(hr), out);
    hr = slot<CreateDerivedPsoFn>(dev, kDevCreateDerivedComputePipelineStateX)(
        dev, null_src, 0, nullptr, __uuidof(ID3D12PipelineState), nullptr);
    CHECK(hr == E_POINTER, "CreateDerivedComputePipelineStateX(ppv=nullptr) must return E_POINTER (hr=0x%08lx)",
          static_cast<unsigned long>(hr));

    // 4. When BX_LOG_FILE is active, verify each refusal was logged without "null pipeline returned".
    const std::string log = read_log();
    if (!log.empty()) {
        CHECK(log_has_refusal_without_null(log, "deserialized graphics (console code)"),
              "log must record deserialized graphics refusal without null pipeline");
        CHECK(log_has_refusal_without_null(log, "deserialized compute (console code)"),
              "log must record deserialized compute refusal without null pipeline");
        CHECK(log_has_refusal_without_null(log, "derived graphics"),
              "log must record derived graphics refusal without null pipeline");
        CHECK(log_has_refusal_without_null(log, "derived compute"),
              "log must record derived compute refusal without null pipeline");
    }

    if (null_pso) slot<ReleaseFn>(null_pso, kRelease)(null_pso);
    slot<ReleaseFn>(dev, kRelease)(dev);

    std::printf("%s: test_d3d12_serialized_pipelines (%d of %d checks passed)\n",
                g_failed ? "FAIL" : "PASS", g_checks - g_failed, g_checks);
    return g_failed ? 1 : 0;
}
