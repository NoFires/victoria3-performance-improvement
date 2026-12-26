// Offline unit tests for Stage M1 mp_gui_diag state machine, rings, privacy redaction,
// paused-time exclusion, OOS Auditor Fix #3 guard, alert rate-limiting, concurrency & formatting.
#include "mp_gui_diag.hpp"

#include <atomic>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

using namespace v3::mp_gui_diag;

namespace {

constexpr std::uint64_t kQpf = 10000000ULL; // 10 MHz -> 10,000 ticks = 1 ms

inline std::uint64_t ms_to_qpc(double ms) noexcept {
    return static_cast<std::uint64_t>(ms * 10000.0);
}

void test_redaction_and_sanitize() {
    char out[kLogMsgMax]{};
    const char* s1 = "Failed to load X:\\Users\\AliceSmith\\Documents\\Paradox\\save.v3\r\nline2\t!";
    sanitize_and_redact(out, sizeof(out), s1, std::strlen(s1));
    assert(std::strstr(out, "AliceSmith") == nullptr);
    assert(std::strstr(out, "X:\\Users\\<user>\\Documents\\Paradox\\save.v3 line2 !") != nullptr);

    const char* s2 = "unix /users/Bob99/game.log and \\USERS\\Charlie\\sub";
    sanitize_and_redact(out, sizeof(out), s2, std::strlen(s2));
    assert(std::strstr(out, "Bob99") == nullptr);
    assert(std::strstr(out, "Charlie") == nullptr);
    assert(std::strstr(out, "/Users/<user>/game.log") != nullptr);
    assert(std::strstr(out, "\\Users\\<user>\\sub") != nullptr);

    // Clamps giant length cleanly without overflowing dst.
    char tiny[16]{};
    const std::string huge(70000, 'x');
    const std::size_t n = sanitize_and_redact(tiny, sizeof(tiny), huge.c_str(), huge.size());
    assert(n == 15 && tiny[15] == '\0');
    assert(std::strcmp(basename_of("a\\b\\c/foo.cpp"), "foo.cpp") == 0);
}

void test_first14_top8_and_paused_exclusion() {
    DiagState st{};
    std::uint64_t t = ms_to_qpc(1000.0);
    st.init(t, kQpf, 3816307413915568132ULL);
    st.hooks_mask.store(0xfffu, std::memory_order_relaxed);

    // Simulate 18 consecutive days; Day 7 has a massive 600s pause in the middle + 2000ms running spike!
    std::uint64_t qev_tot = 0;
    std::int32_t hours = 240; // day 10
    for (int d = 1; d <= 18; ++d) {
        const double run_ms = (d == 7) ? 2000.0 : (d == 14 ? 4200.0 : 120.0 + d * 10.0);
        // First tick of day
        st.on_graphics_sample(t, kQpf, true, true, 4, 0, hours, false, true, d > 4, ms_to_qpc(10.0), qev_tot);
        // Mid-day running slice (half)
        t += ms_to_qpc(run_ms * 0.5);
        qev_tot += ms_to_qpc(run_ms * 0.2);
        st.on_inv_score_167(ms_to_qpc(run_ms * 0.1));
        st.on_gui_update_sample(static_cast<std::uint32_t>(d), d == 7, true, false, true);
        st.on_graphics_sample(t, kQpf, true, true, 4, 0, hours + 12, false, true, d > 4, ms_to_qpc(15.0), qev_tot);

        if (d == 7) {
            // Pause for 600,000 ms (10 minutes)! Must NEVER leak into Day 7 dur_ms!
            st.on_graphics_sample(t + ms_to_qpc(5.0), kQpf, true, false, 4, 0, hours + 12, false, false, true, 0, qev_tot);
            t += ms_to_qpc(600000.0);
            st.on_graphics_sample(t, kQpf, true, false, 4, 0, hours + 12, false, false, true, 0, qev_tot);
            // Resume frame (interval from last paused frame must ALSO be excluded!)
            t += ms_to_qpc(50.0);
            st.on_graphics_sample(t, kQpf, true, true, 4, 0, hours + 12, false, true, true, 0, qev_tot);
        }

        // Second half of day -> advance into next day
        t += ms_to_qpc(run_ms * 0.5);
        hours += 24;
        st.on_graphics_sample(t, kQpf, true, true, 4, 0, hours, false, true, d > 4, ms_to_qpc(10.0), qev_tot);
    }

    assert(st.days_completed == 18);
    assert(st.first_14_count == 14);
    assert(st.top_8_count == 8);
    assert(st.grace_transitions.load() == 1);

    // Verify Day 7 excluded the 600,000 ms pause!
    const DayRecord& day7 = st.first_14_days[6];
    assert(day7.day_index == 7);
    assert(std::fabs(day7.dur_ms - 2000.0) < 1.0);
    assert(std::fabs(day7.qev_0918_ms - 400.0) < 1.0);
    assert(std::fabs(day7.inv_167fca0_ms - 200.0) < 1.0);
    assert(day7.tooltip_max >= 7u);

    // Top 8 sorted descending: Day 14 (4200 ms) first, Day 7 (2000 ms) second!
    assert(st.top_8_days[0].day_index == 14 && std::fabs(st.top_8_days[0].dur_ms - 4200.0) < 1.0);
    assert(st.top_8_days[1].day_index == 7 && std::fabs(st.top_8_days[1].dur_ms - 2000.0) < 1.0);
    assert(st.day_hist[4] >= 2); // 2-5s bucket has Day 7 (2000ms) & Day 14 (4200ms)
}

void test_log_dedup_and_oos_invalid_cmd_alert() {
    DiagState st{};
    const std::uint64_t t0 = ms_to_qpc(1000.0);
    st.init(t0, kQpf, 1ULL);

    const char* m1 = "Script error at X:\\Users\\SecretPlayer\\mod.txt";
    PdxStringView sv1{m1, static_cast<std::uint32_t>(std::strlen(m1)), 0};
    for (int i = 0; i < 10; ++i) {
        st.on_pdx_log("game\\src\\script.cpp", 42, 3, 3, &sv1);
    }
    assert(st.pdx_total_logs.load() == 10);
    assert(st.pdx_level_counts[3].load() == 10);
    assert(!st.has_pending_alert(t0, kQpf));

    // Verify dedup rolled into 1 slot with hit_count == 10 and redacted username.
    int found = 0;
    for (const auto& e : st.logs) {
        if (e.used) {
            ++found;
            assert(e.hit_count == 10);
            assert(std::strcmp(e.file, "script.cpp") == 0);
            assert(std::strstr(e.msg, "SecretPlayer") == nullptr);
            assert(std::strstr(e.msg, "\\Users\\<user>\\mod.txt") != nullptr);
        }
    }
    assert(found == 1);

    // First "Out of sync! Invalid command" triggers immediate alert.
    const char* m2 = "Out of sync! Invalid command 0x1234";
    PdxStringView sv2{m2, static_cast<std::uint32_t>(std::strlen(m2)), 0};
    st.on_pdx_log("session.cpp", 99, 0x10003, 4, &sv2);
    assert(st.invalid_cmd_oos_count.load() == 1);
    assert(st.has_pending_alert(t0, kQpf));
}

void test_oos_auditor_fix3_guard() {
    DiagState st{};
    const std::uint64_t t0 = ms_to_qpc(5000.0);
    st.init(t0, kQpf, 1ULL);

    const std::uint32_t loc[4] = {0x11, 0x22, 0x33, 0x44};
    const std::uint32_t rem_eq[4] = {0x11, 0x22, 0x33, 0x44};
    const std::uint32_t rem_bad[4] = {0x11, 0x99, 0x33, 0xaa};
    const char* cats[4] = {"POPS", "MARKETS", "BUILDINGS", "AI"};

    // 1. Matching arrays MUST NOT record OOS or raise alert.
    assert(!st.record_oos_check(0, 100, loc, 4, rem_eq, 4, cats, 4, t0, kQpf));
    assert(!st.oos.detected && st.oos.dump_count == 0);
    assert(!st.has_pending_alert(t0, kQpf));

    // 2. already_dumped (mgr+0xc8 != 0) MUST NOT record OOS or raise alert.
    assert(!st.record_oos_check(1, 100, loc, 4, rem_bad, 4, cats, 4, t0, kQpf));
    assert(!st.oos.detected && st.oos.dump_count == 0);
    assert(!st.has_pending_alert(t0, kQpf));

    // 3. Real mismatch with already_dumped == 0 records exact mismatches & alerts immediately.
    assert(st.record_oos_check(0, 512, loc, 4, rem_bad, 4, cats, 4, t0 + ms_to_qpc(2000.0), kQpf));
    assert(st.oos.detected && st.oos.dump_count == 1 && st.oos.sync_tick == 512);
    assert(st.oos.mismatch_count == 2);
    assert(st.oos.mismatches[0].idx == 1 && std::strcmp(st.oos.mismatches[0].cat, "MARKETS") == 0);
    assert(st.oos.mismatches[0].local_val == 0x22 && st.oos.mismatches[0].remote_val == 0x99);
    assert(st.oos.mismatches[1].idx == 3 && std::strcmp(st.oos.mismatches[1].cat, "AI") == 0);
    assert(st.has_pending_alert(t0 + ms_to_qpc(2000.0), kQpf));

    // 4. Different array lengths (local_cnt != remote_cnt) also triggers OOS.
    assert(st.record_oos_check(0, 513, loc, 4, rem_eq, 3, cats, 4, t0 + ms_to_qpc(3000.0), kQpf));
    assert(st.oos.dump_count == 2 && st.oos.local_cnt == 4 && st.oos.remote_cnt == 3);
}

void test_freeze_rate_limit_and_formatter_bounds() {
    DiagState st{};
    const std::uint64_t t0 = ms_to_qpc(1000.0);
    st.init(t0, kQpf, 3816307413915568132ULL);

    // 300 ms freeze recorded in ring, does NOT trigger critical 1500ms alert.
    st.record_freeze(FreezeKind::Gfx, ms_to_qpc(300.0), t0 + ms_to_qpc(1000.0), kQpf, 48, 0);
    assert(st.freeze_total.load() == 1);
    assert(!st.has_pending_alert(t0 + ms_to_qpc(1000.0), kQpf));

    // 1800 ms freeze triggers alert immediately (first freeze alert).
    const std::uint64_t t1 = t0 + ms_to_qpc(2000.0);
    st.record_freeze(FreezeKind::SessCmd, ms_to_qpc(1800.0), t1, kQpf, 72, 2);
    assert(st.has_pending_alert(t1, kQpf));

    // Format acknowledges freeze alert & starts 15s cooldown.
    char buf[8192]{};
    QevDiagInput qev{};
    qev.on_0918e00_calls = 42;
    qev.on_0918e00_qpc_total = ms_to_qpc(123.4);
    qev.on_0918e00_qpc_max = ms_to_qpc(9.5);
    qev.ungated_08c60a0_calls = 777;
    st.on_lag_gate(1000, 12, true);
    st.on_lag_gate(1001, 12, true);
    st.on_mp_click_drop(0x308au, 72);
    st.on_disconnect(DisconKind::SteamP2PFail, 4, 76561198012345678ULL, t1, kQpf);
    const std::size_t n = st.format_summary(buf, sizeof(buf), false, t1, kQpf, qev);
    assert(n > 100 && n < sizeof(buf));
    assert(std::strstr(buf, "[diag_runtime]") != nullptr);
    assert(std::strstr(buf, "[diag_qev_inv]") != nullptr);
    assert(std::strstr(buf, "[diag_gui_pace]") != nullptr);
    assert(std::strstr(buf, "[diag_mp]") != nullptr);
    assert(std::strstr(buf, "[diag_freezes]") != nullptr);
    assert(std::strstr(buf, "[diag_pdx_logs]") != nullptr);
    assert(std::strstr(buf, "76561198012345678") == nullptr); // SteamID hashed, never raw!
    assert(!st.has_pending_alert(t1 + ms_to_qpc(1000.0), kQpf));

    // Second >=1500ms freeze within 15s cooldown is rate-limited until cooldown expires.
    const std::uint64_t t2 = t1 + ms_to_qpc(5000.0);
    st.record_freeze(FreezeKind::HotjoinSer, ms_to_qpc(2200.0), t2, kQpf, 96, 2);
    assert(!st.has_pending_alert(t2, kQpf));
    assert(st.has_pending_alert(t1 + ms_to_qpc(15500.0), kQpf));

    // Formatter buffer bounds: cap=0, cap=1, cap=32 never overflow and always NUL-terminate.
    assert(st.format_summary(nullptr, 0, false, t2, kQpf, qev) == 0);
    char b1[1]{'Z'};
    assert(st.format_summary(b1, 1, false, t2, kQpf, qev) == 0 && b1[0] == '\0');
    char b32[33]{};
    b32[32] = '\x5a';
    const std::size_t n32 = st.format_summary(b32, 32, false, t2, kQpf, qev);
    assert(n32 == 31 && b32[31] == '\0' && b32[32] == '\x5a');
}

void test_concurrent_8_threads() {
    DiagState st{};
    const std::uint64_t t0 = ms_to_qpc(1000.0);
    st.init(t0, kQpf, 1ULL);

    std::vector<std::thread> threads;
    threads.reserve(8);
    for (int tid = 0; tid < 8; ++tid) {
        threads.emplace_back([&, tid]() {
            char msg_buf[64]{};
            std::snprintf(msg_buf, sizeof(msg_buf), "worker %d X:\\Users\\TestU%d\\a.txt", tid, tid);
            PdxStringView sv{msg_buf, static_cast<std::uint32_t>(std::strlen(msg_buf)), 0};
            for (int i = 0; i < 400; ++i) {
                st.on_pdx_log("worker.cpp", 10 + tid, 2, (i % 5), &sv);
                st.on_inv_score_167(100);
                st.on_sess_cmd(ms_to_qpc(i == 200 ? 300.0 : 1.0), t0 + ms_to_qpc(i * 10.0), kQpf);
                st.on_steam_send(1024, ms_to_qpc(2.0), kQpf);
                st.on_mp_click_drop(static_cast<std::uint32_t>(0x100 + tid), i * 6);
                if (tid == 0 && (i % 50) == 0) {
                    char tmp[2048]{};
                    QevDiagInput qev{};
                    st.format_summary(tmp, sizeof(tmp), false, t0 + ms_to_qpc(i * 10.0), kQpf, qev);
                }
            }
        });
    }
    for (auto& th : threads) th.join();

    assert(st.pdx_total_logs.load() == 8 * 400);
    assert(st.inv_167_calls.load() == 8 * 400);
    assert(st.sess_cmd_calls.load() == 8 * 400);
    assert(st.steam_send_calls.load() == 8 * 400);
    assert(st.steam_send_stalls.load() == 8 * 400);
    assert(st.click_drop_total.load() == 8 * 400);
    assert(st.freeze_total.load() == 8);
}

} // namespace

int main() {
    test_redaction_and_sanitize();
    test_first14_top8_and_paused_exclusion();
    test_log_dedup_and_oos_invalid_cmd_alert();
    test_oos_auditor_fix3_guard();
    test_freeze_rate_limit_and_formatter_bounds();
    test_concurrent_8_threads();
    std::puts("mp_gui_diag_test: all assertions passed");
    return 0;
}
