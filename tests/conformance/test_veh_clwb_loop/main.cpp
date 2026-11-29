// Synthetic Windows x64 fixture for CLWB range loops under the Rosetta exception path.
//
// CLWB (Intel SDM vol. 2A; 66 0F AE /6 with a memory operand) writes back the cache line that
// contains its operand. It changes no register, no flag and no memory content. Rosetta 2 does not
// run it, so bx_runtime_veh.dll skips it from the illegal-instruction exception. A title flushes
// an address range with a loop of the form
//
//     clwb [reg] ; add reg, 0x40 ; cmp reg, <reg64> ; jbe|jb <the clwb>
//
// which would raise one exception per 64 bytes. The handler completes such a loop in the first
// exception by advancing the pointer register to the last value the loop would have used.
//
// This fixture runs its own machine-code loops (bytes written here, no title code) and checks:
//   * the pointer register's final value against the loop's definition (the value native
//     execution leaves, computed here from the start, the limit and the branch condition);
//   * the number of illegal-instruction exceptions, counted by a handler of its own that runs
//     before BetterXen's: one per loop that matches the form, one per iteration otherwise;
//   * that memory is unchanged.
// On a host that runs CLWB natively no exception is raised and the fixture skips (exit 77).
#include <windows.h>
#include <cstdint>
#include <cstdio>
#include <cstring>

extern "C" uint64_t bx_veh_get_clwb_trap_count(void);   // imports bx_runtime_veh.dll, which installs the handler

namespace {

unsigned failures = 0;
unsigned checks = 0;

void expect(bool passed, const char* name) {
    ++checks;
    if (passed) {
        std::printf("ok: %s\n", name);
    } else {
        std::fprintf(stderr, "FAIL: %s\n", name);
        ++failures;
    }
}

volatile LONG g_illegal = 0;

// Registered first: sees every illegal instruction before BetterXen's handler emulates it.
LONG CALLBACK count_first(PEXCEPTION_POINTERS ep) {
    if (ep->ExceptionRecord->ExceptionCode == EXCEPTION_ILLEGAL_INSTRUCTION) InterlockedIncrement(&g_illegal);
    return EXCEPTION_CONTINUE_SEARCH;
}

using Loop = uint64_t (*)(uint8_t* start, uint8_t* limit);   // rcx = start, rdx = limit; returns the final pointer

// mov rax, rdx ; L: clwb [rcx] ; add rcx, 0x40 ; cmp rcx, rax ; jbe L ; mov rax, rcx ; ret
const uint8_t kJbeRcx[] = {0x48, 0x89, 0xD0, 0x66, 0x0F, 0xAE, 0x31, 0x48, 0x83, 0xC1, 0x40,
                           0x48, 0x39, 0xC1, 0x76, 0xF3, 0x48, 0x89, 0xC8, 0xC3};
// mov r9, rcx ; mov rax, rdx ; L: clwb [r9] ; add r9, 0x40 ; cmp r9, rax ; jbe L ; mov rax, r9 ; ret
const uint8_t kJbeR9[] = {0x49, 0x89, 0xC9, 0x48, 0x89, 0xD0, 0x66, 0x41, 0x0F, 0xAE, 0x31, 0x49, 0x83,
                          0xC1, 0x40, 0x49, 0x39, 0xC1, 0x76, 0xF2, 0x4C, 0x89, 0xC8, 0xC3};
// mov r10, rdx ; L: clwb [rcx] ; add rcx, 0x40 ; cmp rcx, r10 ; jb L ; mov rax, rcx ; ret
const uint8_t kJbRcxR10[] = {0x49, 0x89, 0xD2, 0x66, 0x0F, 0xAE, 0x31, 0x48, 0x83, 0xC1, 0x40,
                             0x4C, 0x39, 0xD1, 0x72, 0xF3, 0x48, 0x89, 0xC8, 0xC3};
// The jbe loop with a NOP before the add, which is not the recognised form:
// mov rax, rdx ; L: clwb [rcx] ; nop ; add rcx, 0x40 ; cmp rcx, rax ; jbe L ; mov rax, rcx ; ret
const uint8_t kOther[] = {0x48, 0x89, 0xD0, 0x66, 0x0F, 0xAE, 0x31, 0x90, 0x48, 0x83, 0xC1,
                          0x40, 0x48, 0x39, 0xC1, 0x76, 0xF2, 0x48, 0x89, 0xC8, 0xC3};

Loop make(const uint8_t* code, size_t size) {
    void* page = VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!page) return nullptr;
    std::memcpy(page, code, size);
    FlushInstructionCache(GetCurrentProcess(), page, size);
    return reinterpret_cast<Loop>(page);
}

// The pointer value native execution leaves: the body runs once, then again while the advanced
// pointer is <= limit (jbe) or < limit (jb).
uint64_t native_final(uint64_t start, uint64_t limit, bool inclusive) {
    uint64_t p = start;
    do {
        p += 64;
    } while (inclusive ? p <= limit : p < limit);
    return p;
}

uint64_t iterations(uint64_t start, uint64_t limit, bool inclusive) { return (native_final(start, limit, inclusive) - start) / 64; }

struct Case {
    const char* name;
    Loop loop;
    bool inclusive;
    size_t start_offset;
    size_t limit_offset;
    LONG want_exceptions;   // 0 = one per iteration
};

} // namespace

int main() {
    (void)bx_veh_get_clwb_trap_count();
    void* first = AddVectoredExceptionHandler(1, count_first);
    const Loop jbe_rcx = make(kJbeRcx, sizeof(kJbeRcx));
    const Loop jbe_r9 = make(kJbeR9, sizeof(kJbeR9));
    const Loop jb_rcx_r10 = make(kJbRcxR10, sizeof(kJbRcxR10));
    const Loop other = make(kOther, sizeof(kOther));
    constexpr size_t kBytes = 1 << 20;
    auto* buffer = static_cast<uint8_t*>(VirtualAlloc(nullptr, kBytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!first || !jbe_rcx || !jbe_r9 || !jb_rcx_r10 || !other || !buffer) {
        std::fprintf(stderr, "FAIL: setup\n");
        return 1;
    }
    for (size_t i = 0; i < kBytes; ++i) buffer[i] = static_cast<uint8_t>(i * 131 + 7);

    // One iteration first: on a host that runs CLWB natively there is nothing to test.
    InterlockedExchange(&g_illegal, 0);
    (void)jbe_rcx(buffer, buffer);
    if (g_illegal == 0) {
        std::printf("SKIP: test_veh_clwb_loop: CLWB raised no exception on this host (it runs natively)\n");
        return 77;
    }

    const Case cases[] = {
        {"jbe, pointer rcx, 1000 lines", jbe_rcx, true, 0, 1000 * 64, 1},
        {"jbe, pointer r9 (REX.B), 1000 lines", jbe_r9, true, 0, 1000 * 64, 1},
        {"jb, limit r10 (REX.R), 1000 lines", jb_rcx_r10, false, 0, 1000 * 64, 1},
        {"jbe, a 6 MiB-style range: unaligned start, limit inside a line", jbe_rcx, true, 40, 12345 * 64 + 17, 1},
        {"jb, limit exactly one line past the start", jb_rcx_r10, false, 0, 64, 1},
        {"jbe, limit below the start (the body runs once)", jbe_rcx, true, 4096, 64, 1},
        {"other loop form: one exception per iteration", other, true, 0, 8 * 64, 0},
    };
    for (const Case& c : cases) {
        const uint64_t start = reinterpret_cast<uint64_t>(buffer) + c.start_offset;
        const uint64_t limit = reinterpret_cast<uint64_t>(buffer) + c.limit_offset;
        InterlockedExchange(&g_illegal, 0);
        const uint64_t got = c.loop(reinterpret_cast<uint8_t*>(start), reinterpret_cast<uint8_t*>(limit));
        const uint64_t want = native_final(start, limit, c.inclusive);
        const LONG want_exceptions = c.want_exceptions ? c.want_exceptions : static_cast<LONG>(iterations(start, limit, c.inclusive));
        char name[200];
        std::snprintf(name, sizeof(name), "%s: final pointer = native value (start+%llu, got start+%llu)", c.name,
                      static_cast<unsigned long long>(want - start), static_cast<unsigned long long>(got - start));
        expect(got == want, name);
        std::snprintf(name, sizeof(name), "%s: %ld exception(s) (got %ld)", c.name, want_exceptions, g_illegal);
        expect(g_illegal == want_exceptions, name);
    }

    bool unchanged = true;
    for (size_t i = 0; i < kBytes && unchanged; ++i) unchanged = buffer[i] == static_cast<uint8_t>(i * 131 + 7);
    expect(unchanged, "memory is unchanged by every loop");

    RemoveVectoredExceptionHandler(first);
    std::printf("%s: test_veh_clwb_loop (%u of %u checks passed)\n", failures ? "FAIL" : "PASS", checks - failures, checks);
    return failures ? 1 : 0;
}
