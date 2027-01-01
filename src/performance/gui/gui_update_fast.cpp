#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <cwchar>
#include "gui_update_fast.hpp"
#include "live_logic.hpp"
#include "../scheduling/pace.hpp"
#include "../scheduling/session_reset.hpp"
#include "../diag/mp_gui_diag.hpp"

namespace v3::gui_update_fast {
namespace {
using UpdateCtxFn = void (WINAPI*)(unsigned char*);
using WalkRootFn = void (WINAPI*)(void*, void*, uint16_t, void**);

UpdateCtxFn orig_update_ctx = nullptr;
WalkRootFn orig_walk_root = nullptr;
int (WINAPI *orig_clear_registry)() = nullptr;
std::atomic<uint64_t> registry_epoch{};

int WINAPI on_clear_registry() {
    pace::ActivityScope clearing(registry_epoch);
    return orig_clear_registry();
}

unsigned char* image = nullptr;
DWORD self_pid = 0;
long long hz = 0;
uint32_t gui_tick_span = kDefaultGuiTicks;

std::atomic<unsigned long long> skip_count{};
std::atomic<unsigned long long> run_count{};

// Main-thread GUI state (0x38cfe00 at ret 0x239e88d runs on the UI/main thread)
thread_local GuiUpdateCache tl_cache{};
thread_local uint64_t tl_session = 1;
thread_local UiLogic tl_owner{};
thread_local v3::pace::WarmupTracker tl_warmup{};

long long qpc_now() noexcept {
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    return q.QuadPart;
}

long long current_mp_pace_ticks() noexcept {
    const unsigned ms = v3::pace::mp_pace_ms();
    return (ms > 0u && hz > 0) ? (hz * static_cast<long long>(ms)) / 1000LL : 0LL;
}

template<class T>
inline T load(const void* p) noexcept {
    T val;
    std::memcpy(&val, p, sizeof(val));
    return val;
}

template<class T>
inline void store(void* p, T val) noexcept {
    std::memcpy(p, &val, sizeof(val));
}

template<size_t N>
bool matches(const unsigned char* base, size_t rva, const char (&bytes)[N]) noexcept {
    return std::memcmp(base + rva, bytes, N - 1) == 0;
}

uint32_t read_gui_ticks_env() noexcept {
    wchar_t buf[32]{};
    const DWORD len = GetEnvironmentVariableW(L"V3PERF_GUI_TICKS", buf,
                                              sizeof(buf) / sizeof(*buf));
    if (!len || len >= sizeof(buf) / sizeof(*buf)) return kDefaultGuiTicks;
    if (std::wcsspn(buf, L"0123456789") != len) return kDefaultGuiTicks;
    wchar_t* end = nullptr;
    const unsigned long long val = std::wcstoull(buf, &end, 10);
    if (!end || *end) return kDefaultGuiTicks;
    return clamp_gui_ticks(val);
}

bool has_recent_foreground_input(uint32_t grace_ms = v3::pace::kSpInputGraceMs) noexcept {
    HWND fg = GetForegroundWindow();
    if (!fg || !IsWindowVisible(fg) || IsIconic(fg)) return false;
    DWORD fg_pid = 0;
    GetWindowThreadProcessId(fg, &fg_pid);
    if (fg_pid != self_pid) return false;
    LASTINPUTINFO lii{sizeof(lii), 0};
    if (!GetLastInputInfo(&lii)) return false;
    return v3::pace::input_is_recent(GetTickCount(), lii.dwTime, grace_ms);
}

bool read_dirty_150(const unsigned char* gui_ctx) noexcept {
    const auto* sub_448 = load<const unsigned char*>(gui_ctx + 0x448);
    if (!sub_448) return true;
    const auto* sub_150 = load<const unsigned char*>(sub_448 + 0x150);
    if (!sub_150) return false;
    return load<uintptr_t>(sub_150 + 0x58) != 0 &&
           load<uint8_t>(sub_150 + 0x60) != 0;
}

GuiRoots read_roots(const unsigned char* ctx) noexcept {
    return {load<uintptr_t>(ctx + 0x110), load<uintptr_t>(ctx + 0x428),
            load<uintptr_t>(ctx + 0xd0), load<uintptr_t>(ctx + 0xd8)};
}

// Compare the live vectors while the GUI owns the state. Never follow a saved widget pointer.
struct BindingSnapshot {
    uint64_t registry{};
    uintptr_t stack{}, serial{};
    int count{};
    uint32_t versions[64]{};
    unsigned char entries[8][32]{};

    bool check(const unsigned char* ctx, const unsigned char* logic, uint32_t n, bool capture) noexcept {
        const auto gen = registry_epoch.load(std::memory_order_acquire);
        if (!orig_clear_registry || pace::ActivityScope::busy(gen) || n > std::size(entries) ||
            static_cast<int>(n) > load<int>(ctx + 0x1c0)) return false;
        const auto* tips = load<const unsigned char*>(ctx + 0x1b8);
        const auto* data = load<const uint32_t*>(logic + 0x108);
        const auto len = load<int>(logic + 0x114);
        const auto a = reinterpret_cast<uintptr_t>(tips);
        const auto b = reinterpret_cast<uintptr_t>(data);
        if (!a || a % 8 || !b || b % alignof(uint32_t) || len < 14 ||
            len > load<int>(logic + 0x110) || len > static_cast<int>(std::size(versions))) return false;
        if (capture) {
            registry = gen;
            stack = a;
            serial = b;
            count = len;
            std::memcpy(entries, tips, n * sizeof(entries[0]));
        } else if (registry != gen || stack != a || serial != b || count != len ||
                   std::memcmp(entries, tips, n * sizeof(entries[0])) != 0) return false;
        for (int i = 0; i < len; ++i) {
            const auto v = __atomic_load_n(data + i, __ATOMIC_RELAXED);
            if (capture) versions[i] = v;
            else if (versions[i] != v) return false;
        }
        return registry_epoch.load(std::memory_order_acquire) == gen;
    }
};
thread_local BindingSnapshot tl_bindings{};

bool running() noexcept {
    const auto* pause_obj = load<const unsigned char*>(image + 0x5c70d28);
    const auto* pause_flag = v3::pace::live_pause_byte(true,
        __atomic_load_n(image + 0x5c9d6db, __ATOMIC_ACQUIRE) != 0, pause_obj);
    return pause_flag && load<uint8_t>(pause_flag) == 0;
}

GuiUpdateInput sample_state(const unsigned char* gui_ctx, long long mp_pace_ticks) noexcept {
    GuiUpdateInput in{};
    if (!gui_ctx || !image) return in;
    in.gui_ctx = reinterpret_cast<uintptr_t>(gui_ctx);
    in.mp_role = __atomic_load_n(image + 0x5c9d578, __ATOMIC_RELAXED);
    in.single_player = (in.mp_role == 0u);
    in.tt_cnt = load<uint32_t>(gui_ctx + 0x1c4);
    in.cmd_epoch = v3::pace::command_epoch();
    if (in.tt_cnt && pace::ActivityScope::busy(in.cmd_epoch))
        in.wait_epoch = pace::command_wait_epoch();
    const auto owner = live_logic(image);
    if (session_reset::changed(tl_session) || tl_owner != owner) {
        tl_cache.invalidate();
        tl_warmup.reset();
        tl_owner = owner;
    }
    const auto* logic = owner.logic;
    if (!logic) return in;
    in.in_game = true;
    in.speed = load<int32_t>(logic + 0x70);
    in.tick_date = load<int32_t>(logic + 8);
    in.first_start_pending = load<uint8_t>(logic + 0x150) != 0;
    in.running = running();
    in.dirty_150 = read_dirty_150(gui_ctx);
    in.roots = read_roots(gui_ctx);
    in.stamp = load<uint16_t>(gui_ctx + 0x4bc);
    in.focus_same = in.roots.focus == load<uintptr_t>(gui_ctx + 0x698);
    in.past_startup_grace = tl_warmup.update_and_ready(
        in.in_game, in.running, in.first_start_pending, in.tick_date);
    const bool mp_eligible = (in.mp_role == 1u || in.mp_role == 2u) && mp_pace_ticks > 0;
    if (is_gui_skip_env_eligible(in)) {
        if (in.single_player) {
            in.recent_input = has_recent_foreground_input(v3::pace::kSpInputGraceMs);
        } else if (mp_eligible) {
            in.recent_input = has_recent_foreground_input(v3::pace::kMpInputGraceMs);
        }
    }
    if (mp_eligible) in.now_qpc = qpc_now();
    return in;
}

struct UpdateFrame;
thread_local UpdateFrame* current = nullptr;

struct UpdateFrame {
    const unsigned char* ctx;
    const GuiUpdateInput& pre;
    bool skip;
    bool stable;
    unsigned skipped = 0;
    unsigned ran = 0;

    UpdateFrame(const unsigned char* gui, const GuiUpdateInput& in, bool reuse) noexcept
        : ctx(gui), pre(in), skip(reuse),
          stable((in.single_player || in.now_qpc > 0) && is_gui_skip_env_eligible(in)) {
        if (pre.tt_cnt && stable) {
            if (!pre.quiescent() || !same_owner() || !same_command() ||
                load<uint32_t>(ctx + 0x1c4) != pre.tt_cnt)
                stable = false;
            else if (!skip || !tl_bindings.check(ctx, tl_owner.logic, pre.tt_cnt, false)) {
                skip = false;
                stable = tl_bindings.check(ctx, tl_owner.logic, pre.tt_cnt, true);
            }
        }
        current = this;
    }

    ~UpdateFrame() { current = nullptr; }

    bool same_owner() const noexcept {
        return tl_owner.logic && tl_session == session_reset::generation() &&
               tl_owner == live_logic(image) &&
               pre.mp_role == __atomic_load_n(image + 0x5c9d578, __ATOMIC_RELAXED);
    }

    bool same_command() const noexcept {
        return pace::command_epoch() == pre.cmd_epoch &&
               (!pre.wait_epoch || pace::command_wait_epoch() == pre.wait_epoch);
    }

    bool unchanged() const noexcept {
        return same_command() &&
               load<uint16_t>(ctx + 0x4bc) == static_cast<uint16_t>(pre.stamp + 1) &&
               load<uint32_t>(ctx + 0x1c4) == pre.tt_cnt && read_roots(ctx) == pre.roots &&
               load<uintptr_t>(ctx + 0x698) == pre.roots.focus && !read_dirty_150(ctx) &&
               running() && load<int32_t>(tl_owner.logic + 0x70) == 4 &&
               !load<uint8_t>(tl_owner.logic + 0x150) &&
               load<int32_t>(tl_owner.logic + 8) == pre.tick_date &&
               (!pre.tt_cnt || tl_bindings.check(ctx, tl_owner.logic, pre.tt_cnt, false)) &&
               same_command();
    }
};

void WINAPI on_update_ctx(unsigned char* gui_ctx) {
    const uintptr_t ret = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) -
                          reinterpret_cast<uintptr_t>(image);
    if (current) {
        current->stable = false;
        tl_owner = {};
    }
    if (ret != 0x239e88d || !gui_ctx || current) {
        tl_cache.invalidate();
        return orig_update_ctx(gui_ctx);
    }

    const long long mp_pace_ticks = current_mp_pace_ticks();
    const GuiUpdateInput pre = sample_state(gui_ctx, mp_pace_ticks);
    if (!pre.in_game) return orig_update_ctx(gui_ctx);
    UpdateFrame frame(gui_ctx, pre, pre.single_player
        ? should_skip_widget_walk(pre, tl_cache, gui_tick_span)
        : should_skip_widget_walk_mp(pre, tl_cache, mp_pace_ticks));
    orig_update_ctx(gui_ctx);
    if (!frame.same_owner()) {
        tl_cache.invalidate();
        tl_warmup.reset();
        return;
    }

    const auto post_tt = load<uint32_t>(gui_ctx + 0x1c4);
    const bool skipped = frame.skipped == 2u && !frame.ran;
    (skipped ? skip_count : run_count).fetch_add(1, std::memory_order_relaxed);
    v3::mp_gui_diag::on_gui_update_sample(pre.tt_cnt, post_tt,
                                          pre.dirty_150, pre.focus_same, pre.recent_input, skipped);
    if (load<uint16_t>(gui_ctx + 0x4bc) != static_cast<uint16_t>(pre.stamp + 1)) {
        tl_cache.invalidate();
        return;
    }
    if (skipped) {
        // Both roots share this visit stamp, even if a binding changed after the walks.
        if (!frame.stable || !frame.unchanged()) tl_cache.invalidate();
        store<uint16_t>(gui_ctx + 0x4bc, pre.stamp);
        return;
    }
    if (frame.stable && !frame.skipped && frame.ran == 2u && frame.unchanged()) {
        const GuiUpdateInput post = sample_state(gui_ctx, mp_pace_ticks);
        if (should_record_after_run(pre, post, frame.ran)) {
            tl_cache.record(post);
            return;
        }
    }
    tl_cache.invalidate();
}

void WINAPI on_walk_root(void* mgr, void* root, uint16_t stamp, void** out) {
    const uintptr_t ret = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) -
                          reinterpret_cast<uintptr_t>(image);
    if (current && (ret == 0x38cfe8b || ret == 0x38cfeae)) {
        auto& f = *current;
        const auto index = f.skipped + f.ran;
        if (f.stable && (index != unsigned(ret == 0x38cfeae) || !f.same_owner() || !f.unchanged()))
            f.stable = false;
        if (f.skip && f.stable) {
            ++f.skipped;
            return;
        }
        ++f.ran;
    }
    orig_walk_root(mgr, root, stamp, out);
}
} // namespace

bool prepare(unsigned char* base, bool enabled) {
    if (!enabled) return true;
    image = base;
    self_pid = GetCurrentProcessId();
    LARGE_INTEGER freq{};
    hz = (QueryPerformanceFrequency(&freq) && freq.QuadPart > 0) ? freq.QuadPart : 0LL;
    gui_tick_span = read_gui_ticks_env();

    const bool sigs_ok =
        matches(base, 0x38cfe00,
                "\x40\x53\x55\x56\x57\x41\x56\x41\x57\x48\x81\xec\x98\x00\x00\x00"
                "\x48\x8b\xf9\x66\xff\x81\xbc\x04\x00\x00\x48\x8b\x81\x48\x04\x00") &&
        matches(base, 0x38cfe21,
                "\x48\x8b\x88\x50\x01\x00\x00\x48\x85\xc9\x74\x16\x48\x83\x79\x58\x00\x74\x0f\x80\x79\x60\x00") &&
        matches(base, 0x38cfec3,
                "\x48\x8b\x87\x10\x01\x00\x00\x48\x39\x87\x98\x06\x00\x00") &&
        matches(base, 0x239e880,
                "\xe8\x9b\x36\x59\x01\x48\x8b\xc8\xe8\x73\x15\x53\x01\x48\x8b\x96") &&
        matches(base, 0x38d6550,
                "\x48\x89\x5c\x24\x08\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57"
                "\x48\x8d\xac\x24\x70\xf9\xff\xff\x48\x81\xec\x90\x07\x00\x00\x49") &&
        matches(base, 0x38cfe78,
                "\x48\x8b\x97\xd0\x00\x00\x00\x48\x8b\x8f\x28\x04\x00\x00\xe8\xc5\x66\x00\x00\x4c\x8d\x8c\x24") &&
        matches(base, 0x38cfe9b,
                "\x48\x8b\x97\xd8\x00\x00\x00\x48\x8b\x8f\x28\x04\x00\x00\xe8\xa2\x66\x00\x00\x48\x8b\x84\x24");
    if (!sigs_ok) return false;

    if (MH_CreateHook(base + 0x38cfe00, reinterpret_cast<void*>(on_update_ctx),
                      reinterpret_cast<void**>(&orig_update_ctx)) != MH_OK) {
        return false;
    }
    if (MH_CreateHook(base + 0x38d6550, reinterpret_cast<void*>(on_walk_root),
                      reinterpret_cast<void**>(&orig_walk_root)) != MH_OK) {
        MH_RemoveHook(base + 0x38cfe00);
        orig_update_ctx = nullptr;
        return false;
    }
    // If lifetime observation is unavailable, only idle frames can reuse the walks.
    if (matches(base, 0x38ccf24,
                "\x44\x3b\xb7\xc4\x01\x00\x00\x0f\x8e\xa2\x00\x00\x00\x44\x3b\xb7\xc0\x01\x00\x00\x7e\x66\x48\x8b") &&
        matches(base, 0x38d002f,
                "\x48\x63\x87\xc4\x01\x00\x00\x85\xc0\x74\x20\x48\x8b\xc8\x48\xc1\xe1\x05\x48\x8b\x87\xb8\x01\x00") &&
        matches(base, 0x1d60ea0,
                "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x57\x48\x83\xec\x20\x48\x8d\x05\xba\x14\xf5\x03\x48\x89")) {
        if (MH_CreateHook(base + 0x1d60ea0, reinterpret_cast<void*>(on_clear_registry),
                          reinterpret_cast<void**>(&orig_clear_registry)) != MH_OK)
            orig_clear_registry = nullptr;
    }
    return true;
}

void stats(unsigned long long* out) {
    out[0] = skip_count.load(std::memory_order_relaxed);
    out[1] = run_count.load(std::memory_order_relaxed);
}

} // namespace v3::gui_update_fast
