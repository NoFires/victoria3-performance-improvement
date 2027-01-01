#include <cassert>
#include <cstdio>
#include <cstring>
#include "gfx_driver_opt.hpp"

using namespace v3::gfx_driver_opt;

namespace {

constexpr std::uint64_t kMiB = 1024ULL * 1024ULL;
constexpr long kOk = 0L;
constexpr long kErrInvalidArg = static_cast<long>(0x80070057UL);

void test_mode_parse() {
    assert(parse_mode(nullptr) == Mode::Off);
    assert(parse_mode("") == Mode::Off);
    assert(parse_mode("0") == Mode::Off);
    assert(parse_mode("off") == Mode::Off);
    assert(parse_mode("maybe") == Mode::Off);
    assert(parse_mode("1") == Mode::Force);
    assert(parse_mode("on") == Mode::Force);
    assert(parse_mode("ON") == Mode::Force);
    assert(parse_mode("auto") == Mode::Auto);
    assert(parse_mode("Auto") == Mode::Auto);
}

void test_adapter_heuristic() {
    // Typical iGPU: 128-512 MiB dedicated, 8-16 GiB shared, hardware flag.
    assert(is_shared_memory_adapter(128u * kMiB, 8192u * kMiB, 0u));
    assert(is_shared_memory_adapter(512u * kMiB, 16384u * kMiB, 0u));
    // Typical dGPU: 8 GiB dedicated, 16 GiB shared -> must NOT trigger.
    assert(!is_shared_memory_adapter(8192u * kMiB, 16384u * kMiB, 0u));
    // Low-VRAM dGPU with tiny shared memory -> must NOT trigger.
    assert(!is_shared_memory_adapter(512u * kMiB, 256u * kMiB, 0u));
    // Software WARP adapter -> must NOT trigger.
    assert(!is_shared_memory_adapter(0u, 8192u * kMiB, kDxgiAdapterFlagSoftware));
}

void test_flag_decision_and_fallback() {
    assert(!should_add_flag(Mode::Off, 0u, true, true));
    assert(!should_add_flag(Mode::Force, kFlagPreventInternalThreading, true, true));
    assert(should_add_flag(Mode::Force, 0u, false, false));
    assert(!should_add_flag(Mode::Auto, 0u, false, true));
    assert(!should_add_flag(Mode::Auto, 0u, true, false));
    assert(should_add_flag(Mode::Auto, 0u, true, true));

    // Case 1: Force succeeds immediately with flag added.
    Stats s1{};
    std::uint32_t seen_flags = 0u;
    int calls = 0;
    long hr = invoke_with_fallback(Mode::Force, 0x20u, false, false,
                                   [&](std::uint32_t f) -> long {
                                       seen_flags = f;
                                       ++calls;
                                       return kOk;
                                   }, s1);
    assert(hr == kOk && calls == 1);
    assert(seen_flags == 0x28u);
    assert(s1.calls == 1u && s1.applied == 1u && s1.retries == 0u && s1.skipped == 0u);

    // Case 2: Flagged attempt fails -> retries exactly once with original flags.
    Stats s2{};
    std::uint32_t seq[2]{};
    int idx = 0;
    hr = invoke_with_fallback(Mode::Auto, 0x01u, true, true,
                              [&](std::uint32_t f) -> long {
                                  seq[idx++] = f;
                                  return idx == 1 ? kErrInvalidArg : kOk;
                              }, s2);
    assert(hr == kOk && idx == 2);
    assert(seq[0] == (0x01u | kFlagPreventInternalThreading));
    assert(seq[1] == 0x01u);
    assert(s2.calls == 1u && s2.applied == 0u && s2.retries == 1u && s2.skipped == 0u);

    // Case 3: Auto on dGPU skips flag cleanly.
    Stats s3{};
    seen_flags = 0u;
    hr = invoke_with_fallback(Mode::Auto, 0x20u, true, false,
                              [&](std::uint32_t f) -> long {
                                  seen_flags = f;
                                  return kOk;
                              }, s3);
    assert(hr == kOk && seen_flags == 0x20u);
    assert(s3.calls == 1u && s3.skipped == 1u && s3.applied == 0u);

    char diag[256]{};
    const std::size_t n = format_summary(diag, sizeof(diag), 1u, Mode::Auto, s2);
    assert(n > 0u && std::strstr(diag, "[gfx_driver_opt] hooked=1 mode=auto") != nullptr);
}

} // namespace

int main() {
    test_mode_parse();
    test_adapter_heuristic();
    test_flag_decision_and_fallback();
    std::puts("gfx_driver_opt_test: ok");
    return 0;
}
