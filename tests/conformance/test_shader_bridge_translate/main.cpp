/*
 * bx_shader_translate_pair through the built bx_shader_bridge.dll (#720).
 *
 * The pair is a small vertex/pixel program of our own, written in GFX10.3 assembly and assembled
 * with the public LLVM assembler (the `textured` case of gfx10-translate's golden files): the
 * vertex shader reads one attribute through the console vertex-fetch call and a constant buffer,
 * the pixel shader samples one texture. What is expected here follows from that program and from
 * the contract in abi/include/bx_shader_bridge.h, not from the translator:
 *   - the layout lines name the fetch, the constant buffer (entry 0) and the texture (entry 1);
 *   - each source has a `main` with the stage's signature;
 *   - the keys are 64-bit FNV-1a of the inputs, computed below.
 * The exact HLSL is compared with the reference translator's output in the crate's own tests.
 */
#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include "bx_shader_bridge.h"

namespace {

const uint32_t kVs[] = {
    0xbe842104, 0xf4080304, 0xfa000000, 0xbf8cc07f, 0xf4280406, 0xfa000000, 0xbf8cc07f, 0x10000810, 0xd54b0001,
    0x004e0a11, 0x7e040280, 0x7e0602f2, 0xf80008cf, 0x03020100, 0xf800020f, 0x03020706, 0xbf810000,
};
const uint32_t kPs[] = {
    0xbe8a047e, 0xbefe0a7e, 0xbefc0302, 0xc8080000, 0xc8090001, 0xc80c0100, 0xc80d0101,
    0xf40c0004, 0xfa000020, 0xf408030a, 0xfa000000, 0x87fe0a7e, 0xbf8cc07f, 0xf0800f08,
    0x00600402, 0xbf8c3f70, 0x10080904, 0xf800180f, 0x07060504, 0xbf810000,
};
/* image_store v0, v[1:2], s[20:27] dmask:0x1 dim:2D ; s_endpgm: not translated. */
const uint32_t kStore[] = {0xf0200108, 0x00050001, 0xbf810000};

int g_checks = 0;
int g_failed = 0;

void check(bool ok, const char* what) {
    ++g_checks;
    if (!ok) {
        ++g_failed;
        std::fprintf(stderr, "FAIL: %s\n", what);
    }
}

uint64_t fnv1a64(const void* data, size_t size) {
    uint64_t h = 14695981039346656037ull;
    for (size_t i = 0; i < size; ++i) h = (h ^ static_cast<const uint8_t*>(data)[i]) * 1099511628211ull;
    return h;
}

std::string text(const uint8_t* p, size_t n) { return p ? std::string(reinterpret_cast<const char*>(p), n) : std::string(); }

using TranslateFn = bx_shader_status_t (*)(const uint8_t*, size_t, const uint8_t*, size_t, bx_shader_pair_translation_t*);
using FreeFn = void (*)(bx_shader_pair_translation_t*);

}  // namespace

int main() {
    HMODULE bridge = LoadLibraryA("bx_shader_bridge.dll");
    if (!bridge) {
        std::fprintf(stderr, "FAIL: test_shader_bridge_translate: bx_shader_bridge.dll does not load (error %lu)\n",
                     static_cast<unsigned long>(GetLastError()));
        return 1;
    }
    auto translate = reinterpret_cast<TranslateFn>(reinterpret_cast<void*>(GetProcAddress(bridge, "bx_shader_translate_pair")));
    auto release = reinterpret_cast<FreeFn>(reinterpret_cast<void*>(GetProcAddress(bridge, "bx_shader_free_pair_translation")));
    if (!translate || !release) {
        std::fprintf(stderr, "FAIL: test_shader_bridge_translate: the bridge does not export the translation entry points\n");
        return 1;
    }
    const auto* vs = reinterpret_cast<const uint8_t*>(kVs);
    const auto* ps = reinterpret_cast<const uint8_t*>(kPs);

    /* 1. A pair that translates. */
    bx_shader_pair_translation_t t;
    std::memset(&t, 0xcc, sizeof(t));
    check(translate(vs, sizeof(kVs), ps, sizeof(kPs), &t) == BX_SHADER_OK, "the pair translates");
    const std::string vs_hlsl = text(t.vs_hlsl, t.vs_hlsl_len);
    const std::string ps_hlsl = text(t.ps_hlsl, t.ps_hlsl_len);
    check(text(t.layout, t.layout_len) == "FETCH 1\nUSE CB 0\nUSE TEX 1\n", "the layout names the fetch, CB 0 and TEX 1");
    check(vs_hlsl.find("main(float4 a0 : ATTR0)") != std::string::npos, "the vertex source takes ATTR0");
    check(vs_hlsl.find("register(b0, space100)") != std::string::npos, "the vertex source declares b0 in space 100");
    check(vs_hlsl.find("SV_Position") != std::string::npos, "the vertex source writes a position");
    check(ps_hlsl.find(": SV_Target0") != std::string::npos, "the pixel source writes target 0");
    check(ps_hlsl.find("register(t1, space100)") != std::string::npos, "the pixel source declares t1 in space 100");
    check(ps_hlsl.find(".Sample(") != std::string::npos, "the pixel source samples");
    check(t.reason == nullptr && t.reason_len == 0, "a translation has no reason");
    check(t.vs_key == fnv1a64(kVs, sizeof(kVs)) && t.ps_key == fnv1a64(kPs, sizeof(kPs)), "the keys are FNV-1a of the inputs");
    check(t.vs_key != t.ps_key, "the two keys differ");
    release(&t);
    check(!t.vs_hlsl && !t.ps_hlsl && !t.layout && !t.reason, "freeing clears the buffers");
    check(t.vs_hlsl_len == 0 && t.ps_hlsl_len == 0 && t.layout_len == 0 && t.vs_key == 0 && t.ps_key == 0,
          "freeing clears the lengths and keys");
    release(&t);      /* a cleared structure */
    release(nullptr); /* none */

    /* 2. The same answer again: no state between calls. */
    bx_shader_pair_translation_t again{};
    check(translate(vs, sizeof(kVs), ps, sizeof(kPs), &again) == BX_SHADER_OK, "the pair translates a second time");
    check(text(again.vs_hlsl, again.vs_hlsl_len) == vs_hlsl && text(again.ps_hlsl, again.ps_hlsl_len) == ps_hlsl,
          "the second translation is identical");
    release(&again);

    /* 3. A stage the translator does not model: refused with its reason, keys still set. */
    bx_shader_pair_translation_t refused;
    std::memset(&refused, 0xcc, sizeof(refused));
    check(translate(vs, sizeof(kVs), reinterpret_cast<const uint8_t*>(kStore), sizeof(kStore), &refused) == BX_SHADER_ERR_UNSUPPORTED,
          "an image store is unsupported");
    check(text(refused.reason, refused.reason_len).find("image_store") != std::string::npos, "the reason names the instruction");
    check(!refused.vs_hlsl && !refused.ps_hlsl && !refused.layout, "a refusal has no sources");
    check(refused.vs_key == fnv1a64(kVs, sizeof(kVs)) && refused.ps_key == fnv1a64(kStore, sizeof(kStore)),
          "a refusal still has its keys");
    release(&refused);

    /* 4. Unreadable inputs. */
    bx_shader_pair_translation_t bad;
    std::memset(&bad, 0xcc, sizeof(bad));
    check(translate(vs, sizeof(kVs), ps, 0, &bad) == BX_SHADER_ERR_INVALID_BLOB, "an empty stage is invalid");
    check(!bad.vs_hlsl && !bad.ps_hlsl && !bad.layout && !bad.reason, "an invalid call leaves no buffers");
    std::memset(&bad, 0xcc, sizeof(bad));
    check(translate(nullptr, 16, ps, sizeof(kPs), &bad) == BX_SHADER_ERR_INVALID_BLOB, "a NULL stage is invalid");
    check(!bad.vs_hlsl && !bad.reason, "a NULL stage leaves no buffers");
    uint8_t container[64] = {'D', 'X', 'B', 'C'};
    std::memset(&bad, 0xcc, sizeof(bad));
    check(translate(container, sizeof(container), ps, sizeof(kPs), &bad) == BX_SHADER_ERR_INVALID_BLOB,
          "a container without console code is invalid");
    check(translate(vs, sizeof(kVs), ps, sizeof(kPs), nullptr) == BX_SHADER_ERR_INVALID_BLOB, "a NULL output is invalid");

    if (g_failed) {
        std::fprintf(stderr, "FAIL: test_shader_bridge_translate (%d of %d checks failed)\n", g_failed, g_checks);
        return 1;
    }
    std::printf("PASS: test_shader_bridge_translate (%d checks)\n", g_checks);
    return 0;
}
