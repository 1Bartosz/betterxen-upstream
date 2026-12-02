/*
 * An unimplemented call names its callers (`stub_caller`), so a blocker can be looked up in the
 * Ghidra results with `bx-cli ghidra <module> <offset>`.
 *
 * Expected, from bx_log.h and runtime_veh: BX_STUB_LOG / BX_VTABLE_STUB_LOG still log their own
 * event unchanged, and each distinct (signature, caller chain) is logged once more as
 * `stub_caller`, detail `<signature> <- module+offset < module+offset < module+offset`, starting
 * with the stub itself. Here the stubs are functions of this executable, so the chain's offsets
 * are checked against the stub and caller functions' own addresses.
 */
#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "bx_log.h"

namespace {

int g_failed = 0;
#define CHECK(cond, ...)                                                       \
    do {                                                                       \
        if (!(cond)) {                                                         \
            ++g_failed;                                                        \
            std::fprintf(stderr, "FAIL: test_stub_caller:%d: ", __LINE__);    \
            std::fprintf(stderr, __VA_ARGS__);                                 \
            std::fprintf(stderr, "\n");                                        \
        }                                                                      \
    } while (0)

__attribute__((noinline)) void stub_api() {
    BX_STUB_LOG("test_stub_caller.dll", "Probe");
    asm volatile("" ::: "memory");   // keep the logger call from becoming a tail call
}

__attribute__((noinline)) void stub_vtable() {
    BX_VTABLE_STUB_LOG("TestInterface", 7u, "Method");
    asm volatile("" ::: "memory");
}

__attribute__((noinline)) void caller_a() {
    stub_api();
    asm volatile("" ::: "memory");
}

__attribute__((noinline)) void caller_b() {
    stub_api();
    asm volatile("" ::: "memory");
}

std::string read_file(const char* path) {
    std::string text;
    if (FILE* f = std::fopen(path, "rb")) {
        char buffer[65536];
        size_t n;
        while ((n = std::fread(buffer, 1, sizeof(buffer), f)) > 0) text.append(buffer, n);
        std::fclose(f);
    }
    return text;
}

size_t count(const std::string& text, const std::string& needle) {
    size_t n = 0;
    for (size_t at = text.find(needle); at != std::string::npos; at = text.find(needle, at + 1)) ++n;
    return n;
}

// The offsets of the first two entries of the chain logged for `signature`, or false.
bool chain_offsets(const std::string& log, const std::string& signature, const std::string& module,
                   size_t occurrence, uintptr_t* first, uintptr_t* second) {
    const std::string head = signature + " <- " + module + "+";
    size_t at = log.find(head);
    for (size_t i = 0; i < occurrence && at != std::string::npos; ++i) at = log.find(head, at + 1);
    if (at == std::string::npos) return false;
    const char* p = log.c_str() + at + head.size();
    char* end = nullptr;
    *first = static_cast<uintptr_t>(std::strtoull(p, &end, 16));
    const std::string next = " < " + module + "+";
    if (std::strncmp(end, next.c_str(), next.size()) != 0) return false;
    *second = static_cast<uintptr_t>(std::strtoull(end + next.size(), nullptr, 16));
    return true;
}

bool inside(uintptr_t offset, void (*function)()) {
    const uintptr_t start = reinterpret_cast<uintptr_t>(function) - reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    return offset > start && offset < start + 0x80;
}

}  // namespace

int main() {
    char log_path[MAX_PATH] = {};
    const DWORD n = GetEnvironmentVariableA("BX_LOG_FILE", log_path, sizeof(log_path));
    if (n == 0 || n >= sizeof(log_path)) {
        std::printf("FAIL: test_stub_caller: BX_LOG_FILE must be set (run under bx-cli run --log)\n");
        return 1;
    }
    const size_t before = read_file(log_path).size();

    for (int i = 0; i < 3; ++i) caller_a();   // one chain, three calls
    caller_b();                               // a second chain through the same stub
    stub_vtable();

    const std::string log = read_file(log_path).substr(before);
    const std::string api = "test_stub_caller.dll!Probe";
    const std::string vtable = "TestInterface[7]::Method";
    CHECK(count(log, "\"event\":\"unimpl_api\",\"detail\":\"" + api + "\"") == 4,
          "the stub's own event must still be logged on every call, unchanged");
    CHECK(count(log, "\"event\":\"stub_caller\"") == 3, "three distinct chains must be logged once each (got %zu)",
          count(log, "\"event\":\"stub_caller\""));
    CHECK(count(log, api + " <- ") == 2, "the API stub must log its two caller chains");
    CHECK(count(log, vtable + " <- ") == 1, "the vtable stub must log its caller chain");

    uintptr_t first = 0, second = 0;
    const std::string exe = "test_stub_caller.exe";
    bool found_a = false, found_b = false;
    for (size_t k = 0; k < 2; ++k) {
        if (!chain_offsets(log, api, exe, k, &first, &second)) continue;
        CHECK(inside(first, stub_api), "the chain must start in the stub (offset %llx)", static_cast<unsigned long long>(first));
        found_a = found_a || inside(second, caller_a);
        found_b = found_b || inside(second, caller_b);
    }
    CHECK(found_a && found_b, "the two chains must name caller_a and caller_b as the stub's callers");
    CHECK(chain_offsets(log, vtable, exe, 0, &first, &second) && inside(first, stub_vtable),
          "the vtable chain must start in its stub");

    if (g_failed) {
        std::printf("FAIL: test_stub_caller (%d failed)\n", g_failed);
        return 1;
    }
    std::printf("PASS: test_stub_caller\n");
    return 0;
}
