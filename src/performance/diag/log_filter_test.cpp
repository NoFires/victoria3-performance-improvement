#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include "log_counts.hpp"

using namespace v3::log_filter;

namespace {

LogMsg make_msg(std::int32_t level, const char* file, std::int32_t line,
                const char* logger, const char* payload) {
    LogMsg m{};
    m.logger_name = {logger, logger ? std::strlen(logger) : 0u};
    m.level = level;
    m.source = {file, line, 0, nullptr};
    m.payload = {payload, payload ? std::strlen(payload) : 0u};
    return m;
}

void test_env_parsing() {
    assert(parse_enabled_env(nullptr));
    assert(parse_enabled_env("1"));
    assert(!parse_enabled_env("0"));
    assert(parse_enabled_env("00"));
    assert(parse_clamped_u32(nullptr, 5u, 1u, 64u) == 5u);
    assert(parse_clamped_u32("", 5u, 1u, 64u) == 5u);
    assert(parse_clamped_u32("0", 5u, 1u, 64u) == 1u);
    assert(parse_clamped_u32("999", 5u, 1u, 64u) == 64u);
    assert(parse_clamped_u32("12", 5u, 1u, 64u) == 12u);
    assert(parse_clamped_u32("abc", 5u, 1u, 64u) == 5u);
    assert(parse_clamped_u32("0", 500u, 0u, 1000u) == 0u);
}

void test_exemptions() {
    // err(4) is NOT blindly exempt so repeated mod error.log spam is deduped (first N kept).
    assert(!is_exempt(make_msg(4, "mod.cpp", 10, "default", "error line")));
    assert(is_exempt(make_msg(5, "mod.cpp", 10, "default", "critical line")));
    assert(is_exempt(make_msg(6, "mod.cpp", 10, "default", "off line")));
    assert(is_exempt(make_msg(2, "synchronizationmanager.cpp", 42, "default", "state ok")));
    assert(is_exempt(make_msg(2, "C:/x/SynchronizationManager.cpp", 42, "default", "x")));
    assert(is_exempt(make_msg(2, "jominiapplication.cpp", 99, "default", "frame")));
    assert(is_exempt(make_msg(2, "tick.cpp", 1, "default", "Processing Tick: 123")));
    assert(is_exempt(make_msg(2, "tick.cpp", 1, "default", "Detected Out of Sync!")));
    assert(is_exempt(make_msg(2, "tick.cpp", 1, "default", "[OOS] checksum mismatch")));
    assert(is_exempt(make_msg(2, "tick.cpp", 1, "default", "oos_hash=1234")));
    assert(is_exempt(make_msg(2, "tick.cpp", 1, "default", "CRITICAL failure")));
    assert(is_exempt(make_msg(2, "tick.cpp", 1, "default", "fatal abort")));
    assert(is_exempt(make_msg(2, "tick.cpp", 1, "sync_log", "normal")));
    assert(is_exempt(make_msg(2, "tick.cpp", 1, "default", "")));
    assert(is_exempt(make_msg(-1, "tick.cpp", 1, "default", "neg")));

    // Non-exempt mod spam words containing "oos" inside an ASCII word must still dedup.
    assert(!is_exempt(make_msg(3, "script.cpp", 12, "default", "cannot choose modifier")));
    assert(!is_exempt(make_msg(3, "script.cpp", 13, "default", "loose reference in mod")));
    assert(!is_exempt(make_msg(2, "script.cpp", 14, "default", "boost applied")));
}

void test_truncated_keys_are_exempt() {
    static FilterState st{};
    Config cfg{};
    cfg.keep_count = 1u;
    const std::string payload(kMaxPayloadHashBytes, 'x');
    const std::string file(kMaxFileHashBytes, 'f');
    const std::string logger(kMaxLoggerHashBytes, 'l');
    const LogMsg limit = make_msg(4, file.c_str(), 7, logger.c_str(), payload.c_str());
    assert(st.record(limit, 1u, cfg).action == Action::PassKeep);
    assert(st.record(limit, 2u, cfg).action == Action::Suppress);

    auto check = [&](const char* source, const char* name, const char* text) {
        const LogMsg msg = make_msg(4, source, 7, name, text);
        assert(st.record(msg, 3u, cfg).action == Action::PassExempt);
    };
    for (const char* tail : {" first", " other", " [OOS]", " fatal"}) {
        check("a.cpp", "mod", (payload + tail).c_str());
    }
    for (const char* tail : {"A", "B"}) {
        check((file + tail).c_str(), "mod", "error");
        check("a.cpp", (logger + tail).c_str(), "error");
    }
}

void test_dedup_and_summary() {
    static FilterState st{};
    st.reset();
    Config cfg{};
    cfg.enabled = true;
    cfg.keep_count = 3u;
    cfg.summary_interval = 4u;
    cfg.window_reset_ms = 1000u;

    const LogMsg spam = make_msg(3, "effect.cpp", 77, "default", "invalid scope\nline2");
    for (int i = 0; i < 3; ++i) {
        const auto d = st.record(spam, 100u, cfg);
        assert(d.action == Action::PassKeep);
    }
    for (int i = 0; i < 3; ++i) {
        const auto d = st.record(spam, 110u, cfg);
        assert(d.action == Action::Suppress);
    }
    const auto dsum = st.record(spam, 120u, cfg);
    assert(dsum.action == Action::EmitSummary);
    assert(dsum.suppressed_count == 4u);

    char buf[kMaxSummaryPayload]{};
    const std::size_t n = format_summary_payload(buf, sizeof(buf), dsum.suppressed_count, spam.payload);
    assert(n > 0u && n < sizeof(buf));
    assert(std::strstr(buf, "suppressed=4") != nullptr);
    assert(std::strchr(buf, '\n') == nullptr);

    // Different line or payload must keep independently.
    const LogMsg other = make_msg(3, "effect.cpp", 78, "default", "invalid scope\nline2");
    assert(st.record(other, 130u, cfg).action == Action::PassKeep);

    // Window expiry resets counter cleanly.
    assert(st.record(spam, 1200u, cfg).action == Action::PassKeep);

    // Repeated non-critical err(4) mod spam keeps first N and suppresses subsequent duplicates.
    const LogMsg err_spam = make_msg(4, "virtualfilesystem.cpp", 569, "error", "missing icon");
    for (int i = 0; i < 3; ++i) {
        assert(st.record(err_spam, 200u, cfg).action == Action::PassKeep);
    }
    assert(st.record(err_spam, 201u, cfg).action == Action::Suppress);

    // Exempt line bypasses suppression even when identical text was repeated.
    const LogMsg oos = make_msg(4, "net.cpp", 9, "default", "OOS detected");
    for (int i = 0; i < 10; ++i) {
        assert(st.record(oos, 1200u, cfg).action == Action::PassExempt);
    }

    assert(st.stats.kept == 8u);
    assert(st.stats.suppressed == 5u);
    assert(st.stats.summaries == 1u);
    assert(st.stats.exempt == 10u);

    char diag[256]{};
    const std::size_t dn = format_diag(diag, sizeof(diag), 1u, cfg, st.stats);
    assert(dn > 0u && std::strstr(diag, "[log_filter] enabled=1") != nullptr);
}

void test_error_counts() {
    static FilterState state{};
    static ErrorCounts counts{};
    Config cfg{};
    auto push = [&](const LogMsg& m, std::uint64_t tick) {
        auto decision = state.record(m, tick, cfg);
        counts.record(m, decision);
    };
    const auto msg = make_msg(4, "src\\test.cpp", 77, "error", " invalid scope\r\n  events/test.txt:4 \n");
    for (unsigned i=0; i<10005; ++i) push(msg, i);
    const auto key = v3perf_log_key("test.cpp:77","invalid scope\nevents/test.txt:4",31);
    auto row = counts.read(&key, 2, 3);
    assert(row.errors == 10007 && row.exempt == 2 && row.critical == 3);
    assert(row.matches == 10005 && row.matches_suppressed == 10000);
    assert(state.stats.summaries == 20 && row.suppressed == state.stats.suppressed);
    push(msg, 70005);
    push(make_msg(3, "test.cpp", 77, "warn", "invalid scope"), 70006);
    push(make_msg(4, "test.cpp", 78, "error", "invalid scope\nevents/test.txt:4"), 70006);
    push(make_msg(4, "test.cpp", 77, "error", "invalid scope\nevents/test.txt:5"), 70006);
    push(make_msg(4, "test.cpp", 77, "other", "invalid scope\nevents/test.txt:4"), 70006);
    row = counts.read(&key, 0, 0);
    assert(row.errors == 10009 && row.matches == 10007 && row.matches_suppressed == 10000);
    // Reuse a filter slot for an unrelated key. Its cached association must be invalidated.
    auto old = slot_index(make_key(msg));
    char text[64];
    for (int i=0; ; ++i) {
        assert(i < 100000);
        std::snprintf(text,sizeof(text),"another %d",i);
        const auto other = make_msg(4, "test.cpp", 77, "error", text);
        if (slot_index(make_key(other)) == old) { push(other, 70007); break; }
    }
    assert(counts.read(&key,0,0).matches == 10007);
    push(msg, 70008);
    assert(counts.read(&key,0,0).matches == 10008);
    assert(counts.read(nullptr,0,0).errors == 10011);
}

void test_disabled_mode_and_eviction() {
    static FilterState st{};
    st.reset();
    Config cfg{};
    cfg.enabled = false;
    const LogMsg m = make_msg(2, "a.cpp", 1, "d", "hi");
    assert(st.record(m, 0u, cfg).action == Action::PassExempt);

    cfg.enabled = true;
    cfg.keep_count = 1u;
    cfg.summary_interval = 0u;
    // Trigger slot eviction by feeding > kTableSlots distinct keys.
    char payload[32]{};
    for (std::size_t i = 0; i < kTableSlots + 64u; ++i) {
        std::snprintf(payload, sizeof(payload), "msg_%zu", i);
        (void)st.record(make_msg(2, "a.cpp", static_cast<std::int32_t>(i), "d", payload), 10u, cfg);
    }
    assert(st.stats.evictions > 0u);
}

} // namespace

int main() {
    test_env_parsing();
    test_exemptions();
    test_truncated_keys_are_exempt();
    test_dedup_and_summary();
    test_error_counts();
    test_disabled_mode_and_eviction();
    std::puts("log_filter_test: ok");
    return 0;
}
