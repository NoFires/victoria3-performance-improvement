#include "low_mem_gfx.hpp"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>

namespace lm = v3::low_mem_gfx;

static void test_mode_and_threshold() {
    assert(lm::parse_low_mem_mode(nullptr) == lm::LowMemMode::auto_detect);
    assert(lm::parse_low_mem_mode("") == lm::LowMemMode::auto_detect);
    assert(lm::parse_low_mem_mode("auto") == lm::LowMemMode::auto_detect);
    assert(lm::parse_low_mem_mode("AUTO") == lm::LowMemMode::auto_detect);
    assert(lm::parse_low_mem_mode("1") == lm::LowMemMode::force_on);
    assert(lm::parse_low_mem_mode("on") == lm::LowMemMode::force_on);
    assert(lm::parse_low_mem_mode("TRUE") == lm::LowMemMode::force_on);
    assert(lm::parse_low_mem_mode("0") == lm::LowMemMode::force_off);
    assert(lm::parse_low_mem_mode("off") == lm::LowMemMode::force_off);
    assert(lm::parse_low_mem_mode("False") == lm::LowMemMode::force_off);
    assert(lm::parse_low_mem_mode("weird") == lm::LowMemMode::auto_detect);

    constexpr std::uint64_t GiB = 1024ULL * 1024ULL * 1024ULL;
    assert(!lm::is_low_mem_active(lm::LowMemMode::auto_detect, 0));
    assert(lm::is_low_mem_active(lm::LowMemMode::auto_detect, 16ULL * GiB));
    assert(lm::is_low_mem_active(lm::LowMemMode::auto_detect, 17ULL * GiB));
    assert(!lm::is_low_mem_active(lm::LowMemMode::auto_detect, 17ULL * GiB + 1ULL));
    assert(!lm::is_low_mem_active(lm::LowMemMode::auto_detect, 32ULL * GiB));
    assert(lm::is_low_mem_active(lm::LowMemMode::force_on, 64ULL * GiB));
    assert(!lm::is_low_mem_active(lm::LowMemMode::force_off, 8ULL * GiB));

    assert(lm::resolve_tex_stream_enabled(true, nullptr));
    assert(!lm::resolve_tex_stream_enabled(false, nullptr));
    assert(lm::resolve_tex_stream_enabled(false, "1"));
    assert(!lm::resolve_tex_stream_enabled(true, "0"));
    assert(lm::resolve_tex_stream_enabled(true, "invalid"));

    assert(lm::parse_tex_stream_mb(nullptr) == 2048u);
    assert(lm::parse_tex_stream_mb("") == 2048u);
    assert(lm::parse_tex_stream_mb("128") == 128u);
    assert(lm::parse_tex_stream_mb("1024") == 1024u);
    assert(lm::parse_tex_stream_mb("4096") == 4096u);
    assert(lm::parse_tex_stream_mb("127") == 2048u);
    assert(lm::parse_tex_stream_mb("4097") == 2048u);
    assert(lm::parse_tex_stream_mb("abc") == 2048u);
    assert(lm::parse_tex_stream_mb("-5") == 2048u);

    assert(lm::env_is_one("1") && !lm::env_is_one("01") && !lm::env_is_one(nullptr));
    assert(lm::env_is_zero("0") && !lm::env_is_zero("00") && !lm::env_is_zero(nullptr));
}

static void test_tex_stream_override_guard() {
    alignas(8) unsigned char cfg[0x30]{};
    const std::uint64_t orig_cap = 512ULL << 20;
    std::memcpy(cfg + lm::kRenderCfgCacheBytesOff, &orig_cap, sizeof(orig_cap));
    {
        lm::TexStreamOverrideGuard guard(cfg, /*want_enable=*/true, 2048u);
        assert(guard.applied);
        assert(cfg[lm::kRenderCfgTexStreamOff] == 1u);
        std::uint64_t live_cap = 0;
        std::memcpy(&live_cap, cfg + lm::kRenderCfgCacheBytesOff, sizeof(live_cap));
        assert(live_cap == (2048ULL << 20));
    }
    // Restored verbatim after orig_3c5da70 returns (zero pdx_settings.json pollution).
    std::uint64_t after_cap = 0;
    std::memcpy(&after_cap, cfg + lm::kRenderCfgCacheBytesOff, sizeof(after_cap));
    assert(cfg[lm::kRenderCfgTexStreamOff] == 0u && after_cap == orig_cap);

    // Already enabled by user -> untouched.
    cfg[lm::kRenderCfgTexStreamOff] = 1u;
    const std::uint64_t user_cap = 1024ULL << 20;
    std::memcpy(cfg + lm::kRenderCfgCacheBytesOff, &user_cap, sizeof(user_cap));
    {
        lm::TexStreamOverrideGuard guard(cfg, true, 2048u);
        assert(!guard.applied);
        std::uint64_t live_cap = 0;
        std::memcpy(&live_cap, cfg + lm::kRenderCfgCacheBytesOff, sizeof(live_cap));
        assert(cfg[lm::kRenderCfgTexStreamOff] == 1u && live_cap == user_cap);
    }

    // Null or disabled -> safe no-op.
    {
        lm::TexStreamOverrideGuard g1(nullptr, true, 2048u);
        lm::TexStreamOverrideGuard g2(cfg, false, 2048u);
        assert(!g1.applied && !g2.applied);
    }
}

static void test_trim_edge_tracker() {
    lm::TrimEdgeTracker tr;
    constexpr auto mib = 1ULL << 20;
    assert(!tr.commit_pressure(2049 * mib));
    assert(tr.commit_pressure(2048 * mib));
    assert(!tr.commit_pressure(0));
    assert(!tr.commit_pressure(3071 * mib));
    assert(!tr.commit_pressure(2047 * mib));
    assert(!tr.commit_pressure(3072 * mib));
    assert(tr.commit_pressure(0));
    // First observation only baselines state (never trims during startup frame).
    assert(!tr.update(/*iconic=*/false, /*paused=*/false, 1000, 1));
    assert(!tr.update(false, false, 2000, 1));

    // Minimize edge triggers once, stays silent while minimized, re-arms on restore.
    assert(tr.update(true, false, 3000, 1));
    assert(!tr.update(true, false, 4000, 1));
    assert(!tr.update(false, false, 5000, 1));
    assert(tr.update(true, false, 6000, 1));
    assert(!tr.update(false, false, 7000, 1));

    // Long pause triggers once at >= 30 s, re-arms after unpause.
    assert(!tr.update(false, true, 10000, 1));
    assert(!tr.update(false, true, 39999, 1));
    assert(tr.update(false, true, 40000, 1));
    assert(!tr.update(false, true, 90000, 1));
    assert(!tr.update(false, false, 91000, 1));
    assert(!tr.update(false, true, 92000, 1));
    assert(tr.update(false, true, 122000, 1));

    // Session reset / load transition triggers once.
    assert(tr.update(false, false, 123000, 2));
    assert(!tr.update(false, false, 124000, 2));

    // Event name formatting (zero heap).
    wchar_t name[64]{};
    assert(lm::format_tasks_ready_event_name(12345ul, name, 64));
    assert(std::wcscmp(name, L"Local\\V3PerfTasksReady_12345") == 0);
    assert(!lm::format_tasks_ready_event_name(12345ul, name, 10));
}

int main() {
    test_mode_and_threshold();
    test_tex_stream_override_guard();
    test_trim_edge_tracker();
    std::puts("PASS low_mem_gfx_test: policy, 17 GiB threshold, tex override guard, Trim edges, event name");
    return 0;
}
