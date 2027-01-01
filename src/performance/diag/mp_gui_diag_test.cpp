// Offline unit tests for Stage M1 mp_gui_diag state machine, rings, privacy redaction,
// paused-time exclusion, OOS Auditor Fix #3 guard, alert rate-limiting, concurrency & formatting.
#include "mp_gui_diag.hpp"
#include "../economy/invest_stage2_fast.hpp"
#include "../scheduling/features.hpp"
#ifdef V3_PROFILE
#include "../scheduling/join_transfer.hpp"
#endif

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

    const char* spaced = "X:\\Users\\Test Alias,O'Name)]\\bin /users/Test Alias";
    sanitize_and_redact(out, sizeof(out), spaced, std::strlen(spaced));
    assert(std::strcmp(out, "X:\\Users\\<user>\\bin /Users/<user>") == 0);

    const char* escaped = R"(X:\\Users\\Alias A\\bin //users//Alias B/log \Users\/Alias C\mod)";
    sanitize_and_redact(out, sizeof(out), escaped, std::strlen(escaped));
    assert(std::strcmp(out, R"(X:\\Users\<user>\\bin //Users/<user>/log \Users\<user>\mod)") == 0);

    const std::string digits(17, '7');
    const std::string ids = "id=" + digits + " n=" + digits.substr(1) + " id=" + digits + "8";
    sanitize_and_redact(out, sizeof(out), ids.data(), ids.size());
    assert(out == "id=<id> n=" + digits.substr(1) + " id=<id>");
    assert(sanitize_and_redact(out, 6, ids.data(), ids.size()) == 5);
    assert(std::strcmp(out, "id=<i") == 0);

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
        st.on_gui_update_sample(d, d, d == 7, true, false, true);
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

    assert(st.gui_tip_skips == 18 && st.gui_tip_frames == 18);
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

void test_menu_discards_partial_day() {
    DiagState st{};
    st.init(0, kQpf, 1);
    st.on_graphics_sample(kQpf, kQpf, true, true, 4, 0, 24, false, false, false, 0, 0);
    st.on_graphics_sample(3 * kQpf, kQpf, true, true, 4, 0, 30, false, false, false, 0, 0);
    st.on_graphics_sample(4 * kQpf, kQpf, false, false, -1, 0, 0, false, false, false, 0, 0);
    st.on_graphics_sample(8 * kQpf, kQpf, true, true, 4, 1, 240, false, false, false, 0, 0);
    assert(st.days_completed == 0 && !st.has_pending_alert(8 * kQpf, kQpf));
    st.on_graphics_sample(9 * kQpf, kQpf, true, true, 4, 1, 264, false, false, false, 0, 0);
    assert(st.days_completed == 1 && st.first_14_days[0].tick_hours == 240);
    assert(st.first_14_days[0].dur_ms == 1000.0);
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

    DiagState long_msg{};
    long_msg.init(t0, kQpf, 1);
    const std::string marker = "Out of sync! Invalid command";
    for (std::size_t offset : {kLogMsgMax - 8, kLogMsgMax + 8, kMaxPdxMsgLen - marker.size(), kMaxPdxMsgLen}) {
        const std::string msg = std::string(offset, 'x') + marker;
        PdxStringView view{msg.data(), static_cast<std::uint32_t>(msg.size() - 1), 1};
        const auto before = long_msg.invalid_cmd_oos_count.load();
        long_msg.on_pdx_log("session.cpp", 99, 0x10003, 4, &view);
        assert(long_msg.invalid_cmd_oos_count.load() == before);
        ++view.len;
        long_msg.on_pdx_log("session.cpp", 99, 0x10003, 4, &view);
        assert(long_msg.invalid_cmd_oos_count.load() == before + (msg.size() <= kMaxPdxMsgLen));
    }
    assert(long_msg.has_pending_alert(t0, kQpf));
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

void test_oos_write_contention() {
    const std::uint32_t local = 1, remote = 2;
    char buf[8192]{};
    for (bool dump : {false, true}) {
        DiagState st{};
        st.init(0, kQpf, 1);
        st.mp_lock.test_and_set();
        st.on_oos_detected(true, kQpf, kQpf);
        assert(!st.record_oos_check(0, 1, &local, 1, &local, 1, nullptr, 0, kQpf, kQpf));
        st.mp_lock.clear();
        st.format_summary(buf, sizeof(buf), false, kQpf, kQpf, {});
        assert(std::strstr(buf, "oos=0/") && std::strstr(buf, "snapshot_ok=1"));

        st.mp_lock.test_and_set();
        if (dump) {
            assert(st.record_oos_check(0, 1, &local, 1, &remote, 1, nullptr, 0, kQpf, kQpf));
        } else {
            st.on_oos_detected(false, kQpf, kQpf);
        }
        st.mp_lock.clear();
        assert(st.has_pending_alert(kQpf, kQpf));
        for (bool reset : {false, true}) {
            st.format_summary(buf, sizeof(buf), reset, kQpf, kQpf, {});
            assert(std::strstr(buf, "oos=1/") && std::strstr(buf, "snapshot_ok=0"));
        }
    }
}

#ifdef V3_PROFILE
void test_oos_category_bounds() {
    constexpr int cap = kOosMismatchCap;
    std::uint32_t local[256]{}, remote[256]{};
    std::fill_n(remote, 256, 1u);
    const char* names[] = {"RANDOM_COUNT"};
    DiagState st{};
    st.init(1000, 1000, v3::feature::mp_resync_guard);
    char buf[8192]{};
    for (const int count : {9, 16, 17, 24, cap, cap + 1}) {
        assert(st.record_oos_check(0, 3324, local, count, remote, count, names, 1, 2000, 1000));
        st.format_summary(buf, sizeof(buf), false, 2000, 1000, {});
        assert(std::strstr(buf, (" mis=" + std::to_string(count) + " ").c_str()));
        std::string expected = "oos_diff: [0:RANDOM_COUNT]";
        for (int i = 1; i < std::min(count, cap); ++i)
            expected += " [" + std::to_string(i) + ":cat_" + std::to_string(i) + "]";
        assert(std::strstr(buf, (expected + "\n").c_str()));
    }
    assert(st.record_oos_check(0, 3325, local, 24, remote, 23, names, 1, 2000, 1000));
    st.format_summary(buf, sizeof(buf), false, 2000, 1000, {});
    assert(std::strstr(buf, "oos=1/") && !std::strstr(buf, "oos_diff:"));
}

void test_network_peak_retention() {
    DiagState st{};
    st.init(1000, 1000, v3::feature::player | v3::feature::mp_resync_guard);
    st.hooks_mask.store(0xfff);
    char buf[8192]{};
    st.format_summary(buf, sizeof(buf), false, 1000, 1000, {});
    assert(std::strstr(buf, "ser_peak_ms=na sess_peak_ms=na xfer_peak_ms=na send_peak_ms=na"));
    st.on_net_return(st.net_send, 1000, 1000, true);
    st.max_mp_role.store(2);
    st.format_summary(buf, sizeof(buf), false, 1000, 1000, {});
    assert(std::strstr(buf, "send_peak_ms=0..0") && std::strstr(buf, "client_checks=na"));
    st.max_mp_role.store(1);
    st.on_hotjoin_ser(18016, 21016, 1000);
    st.on_net_return(st.net_ser, 3000, 21016, false);
    for (int i = 0; i < 40; ++i) {
        st.on_sess_cmd(300, 22000 + 400 * i, 1000);
        st.on_net_return(st.net_cmd, 21700 + 400 * i, 22000 + 400 * i, true);
    }
    st.on_net_return(st.net_xfer, 22000, 22010, false);
    st.on_net_return(st.net_send, 22020, 22030, false);
    st.on_net_return(st.net_send, 22100, 22101, true);
    st.on_net_return(st.net_send, 0, 50000, true);
    st.on_net_return(st.net_send, 30000, 29999, true);
    st.on_net_return(st.net_send, 30000, 1000ULL + UINT32_MAX, true);
    constexpr char msg[] = "Out of sync! Invalid command";
    PdxStringView sv{msg, sizeof(msg)-1, 0};
    st.on_pdx_log("session.cpp", 1, 0, 2, &sv);
    st.format_summary(buf, sizeof(buf), true, 40000, 1000, {});
    assert(std::strstr(buf, "join_ser=1/18016.0ms"));
    const auto* peak = std::strstr(buf, "[diag_freeze_peak] t=20.0s h=0 kind=hotjoin_ser dur=18016.0ms");
    assert(peak && std::strstr(buf, "kind=hotjoin_ser") == std::strstr(peak, "kind=hotjoin_ser"));
    assert(std::strstr(buf, "bad_time=3 ser_peak_ms=2000..20016 sess_peak_ms=36300..36600"));
    assert(std::strstr(buf, "xfer_peak_ms=21000..21010 send_peak_ms=21020..21030"));
    assert(std::strstr(buf, "[diag_error] pdx_errors=1 ser_zero=1 xfer_null=1 send_zero=1"));
    assert(std::strstr(buf, "inv_cmd_oos=1"));
    assert(std::strstr(buf, "missing_hooks=0x0 oos_detail_lost=0 client_checks=missing"));
    st.on_sync_check(true, true, 4, 33000, 1000);
    st.format_summary(buf, sizeof(buf), false, 41000, 1000, {});
    assert(std::strstr(buf, "ser_peak_ms=2000..20016") && std::strstr(buf, "client_checks=observed"));
    st.hooks_mask.store(0xffb);
    st.format_summary(buf, sizeof(buf), false, 41000, 1000, {});
    assert(std::strstr(buf, "client_checks=missing"));
    st.mp_lock.test_and_set();
    st.on_oos_detected(false, 42000, 1000);
    st.mp_lock.clear();
    st.format_summary(buf, sizeof(buf), false, 43000, 1000, {});
    assert(std::strstr(buf, "missing_hooks=0x4 oos_detail_lost=1 client_checks=incomplete"));
    assert(std::strstr(buf, "oos=1/") && std::strstr(buf, "snapshot_ok=0"));
    for (const auto cap : {0u, 1u, 32u, 1024u}) {
        buf[cap] = '!';
        st.format_summary(buf, cap, false, 43000, 1000, {});
        assert(buf[cap] == '!' && (!cap || std::strlen(buf) < cap));
    }
    DiagState off{};
    off.init(1000, 1000, v3::feature::player);
    off.on_net_return(off.net_ser, 1000, 2000, false);
    off.format_summary(buf, sizeof(buf), false, 40000, 1000, {});
    assert(!std::strstr(buf, "[diag_net]") && !std::strstr(buf, "[diag_error]"));
    assert(!off.net_ser.peak.load() && !off.net_ser.zero.load());
}

void test_transfer_scope() {
    struct Probe { unsigned depth{}; void* last{}; } p;
    const auto track = [](void* mgr, const void* info, bool post, void* result) noexcept {
        auto& s = *static_cast<Probe*>(mgr);
        v3::join_transfer::track_create(s.depth, !info, post);
        if (post) s.last = result;
    };
    {
        XferStartScope outer(track, &p, nullptr);
        assert(p.depth == 1);
        try {
            XferStartScope foreign(track, &p, &p);
            assert(p.depth == 2);
            throw 1;
        } catch (int) {}
        assert(p.depth == 1);
        outer.result = &p;
    }
    assert(!p.depth && p.last == &p);
    try {
        XferStartScope failed(track, &p, nullptr);
        throw 2;
    } catch (int) {}
    assert(!p.depth && !p.last);
}

void test_sync_checks() {
    DiagState st{};
    char buf[8192]{};
    st.init(1000, 1000, v3::feature::player | v3::feature::mp_resync_guard);
    const auto snapshot = [&]() {
        st.format_summary(buf, sizeof(buf), true, 8000, 1000, {});
    };
    snapshot();
    assert(std::strstr(buf, "[diag_sync] checks=0 equal=0 skipped=0 lost=0"));
    assert(std::strstr(buf, "first_hour=unknown last_hour=unknown first_diff_tick=unknown"));
    st.last_tick_hours.store(999); // A graphics sample must never stand in for the comparison time.
    st.on_sync_check(false, false, 10, 1500, 1000, 6);
    st.on_sync_check(true, true, 0, 2000, 1000, 0);
    st.on_sync_check(true, true, 50, 3000, 1000);
    snapshot();
    assert(std::strstr(buf, "checks=2 equal=2 skipped=1 lost=0 first_tick=0 last_tick=50 first_s=1.000 last_s=2.000"));
    assert(std::strstr(buf, "first_hour=0 last_hour=unknown first_diff_tick=unknown"));
    assert(std::strstr(buf, "client_checks=incomplete"));
    assert(!st.has_pending_alert(4000, 1000));
    st.mp_lock.test_and_set();
    st.on_sync_check(true, false, 51, 4000, 1000, 12);
    snapshot();
    assert(std::strstr(buf, "[diag_sync] unavailable=1"));
    st.mp_lock.clear();
    st.on_sync_check(true, false, 52, 6000, 1000, 18);
    const std::uint32_t local = 1, remote = 2;
    assert(st.record_oos_check(0, 52, &local, 1, &remote, 1, nullptr, 0, 6000, 1000));
    assert(st.has_pending_alert(6000, 1000));
    snapshot();
    assert(std::strstr(buf, "checks=3 equal=2 skipped=1 lost=1 first_tick=0 last_tick=52 first_s=1.000 last_s=5.000"));
    assert(std::strstr(buf, "first_hour=0 last_hour=18 first_diff_tick=52 first_diff_hour=18 first_diff_s=5.000"));
    assert(std::strstr(buf, "oos=1/") && std::strstr(buf, "oos_diff: [0:cat_0]"));
    assert(!std::strstr(buf, "00000001") && !std::strstr(buf, "00000002"));
    st.on_sync_check(true, false, 53, 7000, 1000, 24);
    snapshot();
    assert(std::strstr(buf, "last_hour=24 first_diff_tick=52 first_diff_hour=18 first_diff_s=5.000"));
    DiagState missing{};
    missing.init(1000, 1000, v3::feature::mp_resync_guard);
    missing.on_sync_check(true, false, 0, 2000, 1000);
    missing.on_sync_check(true, true, 1, 3000, 1000, 6);
    missing.format_summary(buf, sizeof(buf), false, 4000, 1000, {});
    assert(std::strstr(buf, "first_hour=unknown last_hour=6 first_diff_tick=0 first_diff_hour=unknown first_diff_s=1.000"));
}
#else
void test_release_diagnostics() {
    // 1. 32-category oos_diff without truncation, (+N_more), and cnt_mismatch.
    std::uint32_t local[40]{}, remote[40]{};
    for (int i = 0; i < 40; ++i) {
        local[i] = 0x100u + static_cast<std::uint32_t>(i);
        remote[i] = 0x200u + static_cast<std::uint32_t>(i);
    }
    const char* names[] = {"RANDOM_COUNT"};
    DiagState st{};
    st.init(1000, 1000, v3::feature::player);
    st.last_tick_hours.store(60277782);
    st.last_session_gen.store(7);
    char buf[8192]{};

    assert(st.record_oos_check(0, 3324, local, 32, remote, 32, names, 1, 2000, 1000));
    st.format_summary(buf, sizeof(buf), false, 2000, 1000, {});
    assert(std::strstr(buf, "last_h=60277782 gen=7\n"));
    assert(std::strstr(buf, "oos_diff: [0:RANDOM_COUNT 00000100!=00000200]"));
    assert(std::strstr(buf, "[31:cat_31 0000011f!=0000021f]\n"));
    assert(!std::strstr(buf, "_more)"));

    assert(st.record_oos_check(0, 3325, local, 35, remote, 35, names, 1, 2100, 1000));
    st.format_summary(buf, sizeof(buf), false, 2100, 1000, {});
    assert(std::strstr(buf, " mis=35 "));
    assert(std::strstr(buf, "[31:cat_31 0000011f!=0000021f] (+3_more)\n"));

    assert(st.record_oos_check(0, 3326, local, 24, remote, 23, names, 1, 2200, 1000));
    st.format_summary(buf, sizeof(buf), false, 2200, 1000, {});
    assert(std::strstr(buf, "oos_diff: cnt_mismatch=24:23\n"));

    // 2. Release lightweight [diag_sync] tracking.
    DiagState sc{};
    sc.init(1000, 1000, v3::feature::player);
    sc.format_summary(buf, sizeof(buf), false, 1000, 1000, {});
    assert(!std::strstr(buf, "[diag_sync]"));
    sc.on_rel_sync_check(true, 10, 60257900, 1u, 3u);
    sc.on_rel_sync_check(false, 3324, 60277782, 1u, 3u);
    sc.on_rel_sync_check(false, 3325, 60277788, 1u, 3u);
    sc.format_summary(buf, sizeof(buf), false, 2000, 1000, {});
    assert(std::strstr(
        buf,
        "[diag_sync] checks=3 equal=1 first_tick=10 last_tick=3325 "
        "first_diff_tick=3324 first_diff_h=60277782 oos_role=1 oos_gen=3\n"));

    // Host-only OOS (hook_oos_dump never runs; checks == 0, record_oos_context populates first_diff_h).
    DiagState host{};
    host.init(1000, 1000, v3::feature::player);
    host.on_oos_detected(false, 2500, 1000);
    host.record_oos_context(60277782, 2u, 9u);
    host.format_summary(buf, sizeof(buf), false, 2500, 1000, {});
    assert(std::strstr(
        buf,
        "[diag_sync] checks=0 equal=0 first_tick=0 last_tick=0 "
        "first_diff_tick=unknown first_diff_h=60277782 oos_role=2 oos_gen=9\n"));

    // 3. Disconnect history retains all kDisconnectCap (8) entries.
    for (int i = 0; i < 8; ++i) {
        sc.on_disconnect(DisconKind::NakamaHandle, 10 + i, 0, 2000 + i * 1000, 1000);
    }
    sc.format_summary(buf, sizeof(buf), false, 12000, 1000, {});
    for (int i = 0; i < 8; ++i) {
        char needle[32]{};
        std::snprintf(needle, sizeof(needle), "kind=nakama_hdiscon code=%d", 10 + i);
        assert(std::strstr(buf, needle) != nullptr);
    }
}
#endif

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
    for (int i = 0; i < 45; ++i) st.on_mp_click_drop(0x5b23u, i * 6);
    st.on_mp_click_drop(0x29b8u, 72);
    st.on_mp_click_drop(0x308au, 72);
    st.on_mp_click_drop(0x5b22u, 72);
    st.on_mp_click_drop(0x1234u, 72);
    assert(st.click_drop_total.load() == 1 && st.click_drop_count == 1);
    assert(st.click_drops[0].cmd_id == 0x1234u);
    st.astar_mp_bypass.store(311);
    st.on_disconnect(DisconKind::SteamP2PFail, 4, 76561198012345678ULL, t1, kQpf);
    st.on_gui_update_sample(0, 1, false, true, false, true);
    st.on_gui_update_sample(1, 1, false, true, false, false);
    st.on_gui_update_sample(2, 2, false, true, false, true);
    const std::size_t n = st.format_summary(buf, sizeof(buf), false, t1, kQpf, qev);
    assert(n > 100 && n < sizeof(buf));
    assert(std::strstr(buf, "[diag_runtime]") != nullptr);
    assert(std::strstr(buf, "last_h=0 gen=0\n") != nullptr);
    assert(std::strstr(buf, "[diag_qev_inv]") != nullptr);
    assert(std::strstr(buf, "[diag_gui_pace]") != nullptr);
    assert(std::strstr(buf, "tt_skip=1/2") != nullptr);
    assert(std::strstr(buf, "[diag_mp]") != nullptr);
    assert(std::strstr(buf, "click_drops=1 system_no_serial=48 ") != nullptr);
    assert(std::strstr(buf, "astar_mp_bypass=311 snapshot_ok=1") != nullptr);
    assert(std::strstr(buf, "dump=0 sync=0") && std::strstr(buf, "dump_scope=client_diff native_dump=unknown"));
    assert(std::strstr(buf, "[diag_freezes]") != nullptr);
    assert(std::strstr(buf, "[diag_pdx_logs]") != nullptr);
    assert(std::strstr(buf, "76561198012345678") == nullptr); // SteamID hashed, never raw!
    assert(!st.has_pending_alert(t1 + ms_to_qpc(1000.0), kQpf));
    st.mp_lock.test_and_set();
    st.format_summary(buf, sizeof(buf), false, t1, kQpf, qev);
    st.mp_lock.clear();
    assert(std::strstr(buf, "snapshot_ok=0") != nullptr);
    assert(std::strstr(buf, "oos=unknown/") != nullptr);

    // Second >=1500ms freeze within 15s cooldown is rate-limited until cooldown expires.
    const std::uint64_t t2 = t1 + ms_to_qpc(5000.0);
    st.record_freeze(FreezeKind::HotjoinSer, ms_to_qpc(2200.0), t2, kQpf, 96, 2);
    assert(!st.has_pending_alert(t2, kQpf));
    assert(st.has_pending_alert(t1 + ms_to_qpc(15500.0), kQpf));

    // Ring eviction or resetting the reporting window must not erase the lifetime peak.
    for (std::size_t i = 0; i <= kFreezeRingCap; ++i)
        st.record_freeze(FreezeKind::Gfx, ms_to_qpc(1500.0), t2 + i * kQpf, kQpf, 102, 2);
    for (bool reset : {true, false}) {
        st.format_summary(buf, sizeof(buf), reset, t2 + 40 * kQpf, kQpf, qev);
        assert(std::strstr(buf, "[diag_freeze_peak] t=") && std::strstr(buf, "h=96 kind=hotjoin_ser dur=2200.0ms mp=2"));
        assert((std::strstr(buf, "h=102 kind=gfx") != nullptr) == reset);
    }
    st.freeze_lock.test_and_set();
    st.record_freeze(FreezeKind::Gfx, ms_to_qpc(3000.0), t2 + 42 * kQpf, kQpf, 108, 1);
    st.freeze_lock.clear();
    st.format_summary(buf, sizeof(buf), false, t2 + 43 * kQpf, kQpf, qev);
    assert(std::strstr(buf, "[diag_freeze_peak] unavailable=1") && !std::strstr(buf, "h=96 kind=hotjoin_ser"));

    // Formatter buffer bounds: cap=0, cap=1, cap=32 never overflow and always NUL-terminate.
    assert(st.format_summary(nullptr, 0, false, t2, kQpf, qev) == 0);
    char b1[1]{'Z'};
    assert(st.format_summary(b1, 1, false, t2, kQpf, qev) == 0 && b1[0] == '\0');
    char b32[33]{};
    b32[32] = '\x5a';
    const std::size_t n32 = st.format_summary(b32, 32, false, t2, kQpf, qev);
    assert(n32 == 31 && b32[31] == '\0' && b32[32] == '\x5a');
}

#ifdef V3_PROFILE
unsigned cpu_reads{};
bool fake_cpu(std::uint64_t& owner, std::uint64_t& process) noexcept {
    ++cpu_reads;
    owner = cpu_reads * 20000;
    process = cpu_reads * 170000;
    return true;
}

void test_week_task_cpu() {
    constexpr auto mode = v3::feature::smart_pace | v3::feature::mp_resync_guard;
    constexpr unsigned trade = 0x5c762b0, employment = 0x5c76310;
    week_task.image_size = 0x6000000;
    std::uint64_t qpc = 2000;
    auto clock = [&] { return qpc; };
    auto run = [&] { assert(!week_task.owner.load()); qpc += 11; };
    for (unsigned role : {1u, 2u}) {
        DiagState st{};
        st.init(1000, 1000, mode);
        cpu_reads = 0;
        for (int slot = 1; slot <= kTaskOnly; ++slot) {
            week_task.begin(slot, 8, fake_cpu);
            week_task.time(8, trade, run, clock);
            week_task.time(8, employment, run, clock);
        }
        for (int i = 0; i < 2; ++i) {
            week_task.begin(0, 8, fake_cpu);
            // VC weekly commands have 245 outer tasks. Only two need CPU snapshots.
            for (unsigned k = 1; k <= 243; ++k)
                week_task.time(8, k, [&] { ++qpc; }, clock);
            assert(cpu_reads == 4u * i);
            week_task.time(8, trade, run, clock);
            week_task.time(8, employment, run, clock);
            week_task.owner.store(0);
            st.on_week(0, 210 + i * 168, {2000}, {3000, 300000, 500000}, role);
        }
        assert(cpu_reads == 8);
        st.on_week(0, 546, {3000}, {}, role); // Invalidated generation.
        st.on_week(0, 546, {3000}, {4000}, 3 - role);
        week_task.begin(0, 8, fake_cpu);
        try {
            week_task.time(8, trade, [] { throw 13; }, clock);
            assert(false);
        } catch (int code) { assert(code == 13 && week_task.owner.load() == 8); }
        week_task.time(8, employment, [&] { qpc -= 1; }, clock);
        week_task.owner.store(0);
        st.on_week(0, 546, {3000}, {4000}, role);
        char out[8192]{};
        st.format_summary(out, sizeof(out), false, 5000, 1000, {});
        assert(st.week_lost == 2 && st.week[0].calls == 3);
        assert(std::strstr(out, "task_cpu=5c762b0 phase=42 n=2 wall_ms=22.0 owner_ms=4.0 process_ms=34.0 lost=1"));
        assert(std::strstr(out, "task_cpu=5c76310 phase=42 n=2 wall_ms=22.0 owner_ms=4.0 process_ms=34.0 lost=1"));
    }
    DiagState failed{};
    failed.init(1000, 1000, mode);
    cpu_reads = 0;
    week_task.begin(0, 8, [](std::uint64_t& owner, std::uint64_t& process) noexcept {
        fake_cpu(owner, process);
        if (cpu_reads == 2) process = 0;
        return cpu_reads != 3;
    });
    week_task.time(8, trade, run, clock); // Counter regressed on exit.
    week_task.time(8, trade, run, clock); // Entry read failed.
    week_task.time(8, employment, run, clock);
    week_task.owner.store(0);
    failed.on_week(0, 210, {2000}, {3000, 300000, 500000});
    char out[8192]{};
    failed.format_summary(out, sizeof(out), false, 5000, 1000, {});
    assert(std::strstr(out, "tasks_phase=42 n=3 ms=33.0 lost=0"));
    assert(std::strstr(out, "task_cpu=5c762b0 phase=42 n=0 wall_ms=0.0 owner_ms=0.0 process_ms=0.0 lost=2"));
    assert(std::strstr(out, "task_cpu=5c76310 phase=42 n=1 wall_ms=11.0 owner_ms=2.0 process_ms=17.0 lost=0"));
    week_task.image_size = 0;
}

void test_slow_tasks() {
    constexpr auto mode = v3::feature::smart_pace | v3::feature::mp_resync_guard | v3::feature::mp_join_fast;
    DiagState st{};
    st.init(1000, 1000, mode);
    week_task.image_size = 0x6000000;
    constexpr int h = 60258006; // 1878.10.8 06, before the 12→18 stall.
    constexpr int slot = week_slot(mode, 2, 0x308a, 0, h, true);
    static_assert(slot == kTaskOnly && week_task_group(slot) == -1);
    static_assert(week_slot(mode, 2, 0x308a, 0, h, false) < 0);
    static_assert(week_slot(mode, 2, 0x308a, 1, h, true) < 0);
    static_assert(week_slot(mode, 1, 0x308a, 0, h, true) == kTaskOnly);
    static_assert(week_slot(mode, 1, 0x308a, 0, 60257946, true) == 0);
    static_assert(week_slot(mode, 1, 0x308a, 0, 60257946, false) < 0);
    static_assert(week_slot(mode, 1, 0x308a, 0, h, false) < 0);
    static_assert(week_slot(mode, 1, 0x308a, 1, h, true) < 0);
    static_assert(week_slot(mode, 0, 0x308a, 0, h, true) < 0);
    static_assert(week_slot(mode, 3, 0x308a, 0, h, true) < 0);
    static_assert(week_slot(mode, 2, 0x5b22, 0, h, true) < 0);
    week_task.begin(slot, 8);
    assert(week_task.owner.load() == 8);
    std::uint64_t now = 2000;
    for (unsigned key : {1u, 2u, 3u, 4u, 5u, 4u, 0u})
        week_task.time(8, key, [&] { assert(!week_task.owner.load()); now += key; }, [&] { return now; });
    week_task.owner.store(0);
    cpu_reads = 0;
    st.on_week(slot, h, {2000}, {3999}, 2, fake_cpu);
    assert(cpu_reads == 0);
    st.on_week(slot, h, {2000, 10000, 70000}, {4000, 360000, 4240000});
    char out[8192]{};
    st.format_summary(out, sizeof(out), false, 5000, 1000, {});
    assert(std::strstr(out, "tasks_slow=1 role=2 h=60258006 span_ms=1000..3000 wall_ms=2000.0 owner_ms=35.0 process_ms=417.0 n=6 ms=19.0 lost=1 top_rva_n_ms=4/2/8.0,5/1/5.0,3/1/3.0,2/1/2.0"));
    assert(!std::strstr(out, "tasks_phase="));
    assert(!std::strstr(out, "task_cpu="));
    assert(st.slow_count == 1 && !st.week_lost.load());
    st.on_week(slot, h, {5000}, {}); // Generation/role change.
    st.week_lock.test_and_set();
    st.on_week(slot, h, {5000}, {8000});
    st.week_lock.clear();
    assert(st.slow_count == 1 && st.slow_lost.load() == 2 && !st.week_lost.load());
    st.on_week(slot, h, {5000}, {57000, 5500000, 800000000}, 1);
    week_task.begin(slot, 8);
    week_task.owner.store(0);
    for (unsigned i = 0; i < 5; ++i) st.on_week(slot, h + 6, {60000}, {62000});
    st.format_summary(out, sizeof(out), false, 63000, 1000, {});
    assert(std::strstr(out, "[diag_slow] count=7 lost=2"));
    assert(std::strstr(out, "tasks_slow=2 role=1 h=60258006 span_ms=4000..56000 wall_ms=52000.0 owner_ms=550.0 process_ms=80000.0 n=6"));
    assert(!std::strstr(out, "tasks_slow=4 ") && std::strstr(out, "tasks_slow=5 "));
    assert(std::strstr(out, "tasks_slow=7 role=2 h=60258012 span_ms=59000..61000 wall_ms=2000.0 owner_ms=0.0 process_ms=0.0 n=0"));
    st.on_week(slot, h, {62000}, {64000}, 2, fake_cpu);
    assert(cpu_reads == 1 && st.slow_count == 8);
    st.on_week(slot, h, {62000}, {64000}, 2,
               [](std::uint64_t&, std::uint64_t&) noexcept { return false; });
    assert(st.slow_count == 8 && st.slow_lost.load() == 3);
    for (const auto& row : st.week) assert(!row.calls);
    week_task.image_size = 0;
}

void test_week_tasks() {
    constexpr auto trial = v3::feature::smart_pace | v3::feature::mp_resync_guard | v3::feature::mp_join_fast;
    static_assert(trial == 13835058059577131008ULL && week_tasks_enabled(trial));
    static_assert(week_tasks_enabled(trial | v3::feature::pop_set_fast));
    static_assert(!week_tasks_enabled(v3::feature::player));
    static_assert(!week_tasks_enabled(v3::feature::mp_resync_guard));
    for (auto incompatible : {7, 37, 46, 47}) assert(!week_tasks_enabled(trial | (1ULL << incompatible)));

    DiagState st{};
    st.init(1000, 1000, trial);
    WeekPoint a{2000}, b{4000};
    week_task.image_size = 0x6000000;
    unsigned ran = 0;
    std::uint64_t qpc = 2000;
    auto clock = [&] { return qpc; };
    for (int slot = 0; slot < 5; ++slot) {
        week_task.begin(slot, 8);
        if (slot == 1 || slot == 2) {
            assert(week_task.owner.load() == 8);
            week_task.owner.store(0);
            st.on_week(slot, kWeekPhase[slot], a, b);
            continue;
        }
        assert(week_task.owner.load() == 8);
        try {
            week_task.time(8, 43, [] { throw 17; }, clock);
            assert(false);
        } catch (int code) { assert(code == 17 && week_task.owner.load() == 8); }
        for (unsigned key : {43u, 44u, 43u, 0u, 0x6000000u})
            week_task.time(8, key, [&] { assert(!week_task.owner.load()); ++ran; qpc += 5; }, clock);
        week_task.owner.store(0);
        st.on_week(slot, kWeekPhase[slot], a, {}); // Discard a generation/role change.
        st.on_week(slot, kWeekPhase[slot], a, b);
        const auto r = st.task_tables[week_task_group(slot)].report();
        assert(r.n == 3 && r.ticks == 15 && r.lost == 3 && r.top[0].key == 43 && r.top[0].calls == 2);
    }
    char out[8192]{};
    st.format_summary(out, sizeof(out), false, 5000, 1000, {});
    assert(ran == 15 && std::strstr(out, "ig_fb=0 mov_fb=0"));
    assert(std::strstr(out, "tasks_phase=42 n=3 ms=15.0 lost=3 top_rva_n_ms=2b/2/10.0,2c/1/5.0"));
    assert(std::strstr(out, "tasks_phase=18 ") && std::strstr(out, "tasks_phase=66 "));
    assert(!std::strstr(out, "tasks_phase=48 ") && !std::strstr(out, "tasks_phase=54 "));
    assert(st.slow_count == 5 && st.week[0].calls == 1 && st.week[1].calls == 1);
    DiagState client{};
    client.init(1000, 1000, trial);
    for (int i = 0; i < 5; ++i)
        assert(week_slot(trial, 1, 0x308a, 0, 168 + kWeekPhase[i], true) == i);
    week_task.begin(0, 8);
    week_task.time(8, 43, [&] { qpc += 42; }, clock);
    week_task.owner.store(0);
    client.on_week(0, 210, {2000}, {3000, 3000000, 20000000}, 1);
    client.on_week(0, 378, a, b, 2);
    client.format_summary(out, sizeof(out), false, 5000, 1000, {});
    assert(client.week_lost == 1 && client.week[0].calls == 1);
    assert(std::strstr(out, "sample=1/256 role=1"));
    assert(std::strstr(out, "phase=42 n=1 wall_ms=1000.0 owner_ms=300.0 process_ms=2000.0"));
    assert(std::strstr(out, "tasks_phase=42 n=1 ms=42.0 lost=0 top_rva_n_ms=2b/1/42.0"));
    week_task.image_size = 0;
}

void test_week_commands() {
    constexpr auto mode = v3::feature::player | v3::feature::mp_resync_guard;
    constexpr auto trial = v3::feature::mp_resync_guard | v3::feature::mp_join_fast |
                           v3::feature::smart_pace | v3::feature::pop_set_fast;
    static_assert(trial == 14987979564183977984ULL);
    for (int i = 0; i < 15; ++i) {
        const int h = 60257952 + 168 * i;
        // The command enters one six-hour tick before the logged interval.
        for (int day : {-24, 0, 24}) {
            const int pre = h + day - 6;
            const int slot = week_slot(trial, 2, 0x308a, 0, pre);
            assert(slot == (day < 0 ? 4 : day > 0 ? 3 : 0));
            assert(kWeekPhase[slot] == pre % 168);
            assert(week_slot(mode, 2, 0x308a, 0, pre) == slot);
        }
        assert(week_slot(mode, 2, 0x308a, 0, h) == 1);
        assert(week_slot(mode, 2, 0x308a, 0, h + 6) == 2);
        assert(week_slot(mode, 2, 0x308a, 0, h + 24) < 0);
        assert(week_slot(mode, 2, 0x308a, 0, h - 24) < 0);
    }
    constexpr int h = 60258120;
    for (int skip : {0, -1, 60258012, h + 12})
        assert(week_slot(mode, 2, 0x308a, 0, skip) < 0);
    assert(week_slot(mode, 1, 0x308a, 0, h) < 0);
    assert(week_slot(mode, 2, 0x308a, 1, h) < 0);
    assert(week_slot(mode, 2, 0x29b8, 0, h) < 0);
    assert(week_slot(v3::feature::player, 2, 0x308a, 0, h) < 0);
    for (std::uint32_t seed : {1u, 0x12345u, 0xfed1357u}) {
        unsigned bins[4]{};
        for (unsigned i = 0; i < 262144; ++i)
            if (sample_remove(seed)) ++bins[i % 4];
        for (auto n : bins) assert(n > 150 && n < 370);
    }
    DiagState st{};
    st.init(1000, 1000, mode);
    WeekPoint a{2000, 10000, 20000, 10, 20, 100, 150};
    WeekPoint b{3999, 50000, 140000, 20, 40, 110, 270};
    st.current = {{2, 1}, {10, 3}, 2, 7, 1};
    st.on_week(1, h, a, b);
    st.on_week(1, h, b, a);
    st.on_week(1, h, a, {});
    st.week_lock.test_and_set();
    st.on_week(1, h, a, b);
    st.week_lock.clear();
    char out[4096]{};
    st.format_summary(out, sizeof(out), false, 4000, 1000, {});
    assert(std::strstr(out, "[diag_week] lost=3"));
    assert(std::strstr(out, "phase=48 n=1 wall_ms=1999.0 owner_ms=4.0 process_ms=12.0 qev_ms=10.0 inv_ms=20.0"));
    assert(std::strstr(out, "ig_fb=10 mov_fb=120 peak_h=60258120 peak_ms=1000..2999"));
    assert(std::strstr(out, "ig_sample=2/10.000ms mov_sample=1/3.000ms owner_sample=2/7.000ms count_ms=1.000"));
    st.init(1000, 1000, v3::feature::player);
    st.format_summary(out, sizeof(out), false, 4000, 1000, {});
    assert(!std::strstr(out, "[diag_week]"));
}
#endif

void test_host_server_false_pause_fix() {
    // Reproduces -host_server MP new game where UI 0x0cb3cc3 never cleared first_start_pending.
    DiagState mp_st{};
    std::uint64_t t = ms_to_qpc(1000.0);
    mp_st.init(t, kQpf, v3::feature::mp_resync_guard);
    std::int32_t hours = 24;
    for (int step = 0; step < 16; ++step) {
        mp_st.on_graphics_sample(t, kQpf, true, false, 4, 2, hours, false, false, false,
                                 ms_to_qpc(5.0), 0ULL,
                                 true, true, true, false, true);
        t += ms_to_qpc(50.0);
        hours += 6;
    }
    char buf[8192]{};
    mp_st.format_summary(buf, sizeof(buf), false, t, kQpf, {});
    assert(mp_st.frames_in_game_running.load() == 16);
    assert(mp_st.frames_paused.load() == 0);
    assert(std::strstr(buf, "days=3") != nullptr || std::strstr(buf, "days=4") != nullptr);
    assert(std::strstr(buf, "raw_state=ig:1,run:1,pobj:1,pb:0,fsp:1") != nullptr);

    // SP with first_start_pending=true and static tick_hours must remain paused.
    DiagState sp_st{};
    std::uint64_t st_t = ms_to_qpc(1000.0);
    sp_st.init(st_t, kQpf, v3::feature::player);
    for (int i = 0; i < 4; ++i) {
        sp_st.on_graphics_sample(st_t, kQpf, true, false, 4, 0, 0, false, false, false,
                                 ms_to_qpc(5.0), 0ULL,
                                 true, true, true, false, true);
        st_t += ms_to_qpc(50.0);
    }
    assert(sp_st.frames_in_game_running.load() == 0);
    assert(sp_st.frames_paused.load() == 4);
    sp_st.format_summary(buf, sizeof(buf), false, st_t, kQpf, {});
    assert(std::strstr(buf, "raw_state=ig:1,run:1,pobj:1,pb:0,fsp:1") != nullptr);

    // SP with first_start_pending=true unlocks day tracking once tick_hours advances.
    sp_st.on_graphics_sample(st_t, kQpf, true, false, 4, 0, 6, false, false, false,
                             ms_to_qpc(5.0), 0ULL,
                             true, true, true, false, true);
    assert(sp_st.frames_in_game_running.load() == 1);
    assert(sp_st.frames_paused.load() == 4);

    // Reloading an earlier save resets tick_advanced so Day 0 with first_start_pending stays paused.
    st_t += ms_to_qpc(50.0);
    sp_st.on_graphics_sample(st_t, kQpf, true, false, 4, 0, 0, false, false, false,
                             ms_to_qpc(5.0), 0ULL,
                             true, true, true, false, true);
    assert(sp_st.frames_in_game_running.load() == 1);
    assert(sp_st.frames_paused.load() == 5);

    // Returning to main menu clears tick_advanced for the next new SP game too.
    st_t += ms_to_qpc(50.0);
    sp_st.on_graphics_sample(st_t, kQpf, true, false, 4, 0, 12, false, false, false,
                             ms_to_qpc(5.0), 0ULL,
                             true, true, true, false, true);
    assert(sp_st.frames_in_game_running.load() == 2);
    st_t += ms_to_qpc(50.0);
    sp_st.on_graphics_sample(st_t, kQpf, false, false, 0, 0, 0, false, false, false,
                             ms_to_qpc(5.0), 0ULL,
                             false, false, true, false, true);
    st_t += ms_to_qpc(50.0);
    sp_st.on_graphics_sample(st_t, kQpf, true, false, 4, 0, 0, false, false, false,
                             ms_to_qpc(5.0), 0ULL,
                             true, true, true, false, true);
    assert(sp_st.frames_in_game_running.load() == 2);
    assert(sp_st.frames_paused.load() == 6);
    st_t += ms_to_qpc(50.0);
    sp_st.on_graphics_sample(st_t, kQpf, true, false, 4, 0, 0, false, false, false,
                             ms_to_qpc(5.0), 0ULL,
                             true, true, true, false, true);
    assert(sp_st.frames_in_game_running.load() == 2);
    assert(sp_st.frames_paused.load() == 7);
}

void test_role_without_graphics() {
    DiagState st{};
    st.init(1000, 1000, v3::feature::mp_resync_guard);
    st.observe_role(1);
    st.on_sess_cmd(2100, 3200, 1000);
    char buf[8192]{};
    st.format_summary(buf, sizeof(buf), false, 3200, 1000, {});
    assert(std::strstr(buf, "mp_role=1 max_mp=1"));
    assert(std::strstr(buf, "kind=sess_cmd dur=2100.0ms mp=1"));
#ifdef V3_PROFILE
    assert(std::strstr(buf, "client_checks=missing"));
#endif
    st.observe_role(2);
    st.on_hotjoin_ser(2050, 5300, 1000);
    st.observe_role(0);
    st.format_summary(buf, sizeof(buf), false, 5300, 1000, {});
    assert(std::strstr(buf, "mp_role=0 max_mp=2"));
    assert(std::strstr(buf, "kind=hotjoin_ser dur=2050.0ms mp=2"));
    assert(!st.frames_in_game_running.load());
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
    test_menu_discards_partial_day();
    test_log_dedup_and_oos_invalid_cmd_alert();
    test_oos_auditor_fix3_guard();
    test_oos_write_contention();
#ifdef V3_PROFILE
    test_oos_category_bounds();
    test_network_peak_retention();
    test_week_commands();
    test_week_task_cpu();
    test_slow_tasks();
    test_week_tasks();
    test_transfer_scope();
    test_sync_checks();
#else
    test_release_diagnostics();
#endif
    test_freeze_rate_limit_and_formatter_bounds();
    test_host_server_false_pause_fix();
    test_role_without_graphics();
    test_concurrent_8_threads();
    static_assert(std::is_same_v<InvScore167OrigFn, v3::invest_stage2_fast::Stage2OrigFn>);
    static_assert(std::is_same_v<InvScore167Delegate, decltype(&v3::invest_stage2_fast::dispatch)>);
    std::puts("mp_gui_diag_test: all assertions passed");
    return 0;
}
