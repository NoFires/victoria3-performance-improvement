#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <MinHook.h>
#include <cstring>
#include <iterator>
#include "session_reset.hpp"
#ifdef V3_PROFILE
#include "../memory/join_deflate.hpp"
#endif

namespace v3::pop_set_fast { void reset_session() noexcept; }
namespace v3::supply_astar_fast { void reset_session() noexcept; }
namespace v3::state_trades_fast { void reset_session() noexcept; }
namespace v3::gui_cache { void reset_session() noexcept; }
namespace v3::pace { void reset_session() noexcept; }
namespace v3::mi_worker_collect { void on_session_reset() noexcept; }

namespace v3::session_reset {
namespace {
using AccessFn = void (WINAPI*)();
using LoadFn = bool (WINAPI*)(void*, const void*, void*);
using CommandFn = void (WINAPI*)(void*);
AccessFn orig_destroyed = nullptr;
AccessFn orig_initialized = nullptr;
LoadFn orig_load = nullptr;
CommandFn orig_resync = nullptr;
CommandFn orig_hotjoin = nullptr;

void reset_all_caches(Reset why) noexcept {
    const auto gen = g_session_gen.fetch_add(1, std::memory_order_acq_rel) + 1;
    if (gen <= max_recorded_gen) {
        // One atomic sample: generation (24), thread ID (32, never logged), reason (8).
        const auto event = (gen << 40) | (std::uint64_t{GetCurrentThreadId()} << 8) |
                           static_cast<unsigned char>(why);
        history[gen % history_size].store(event, std::memory_order_release);
    }
    pop_set_fast::reset_session();
    supply_astar_fast::reset_session();
    state_trades_fast::reset_session();
    gui_cache::reset_session();
    pace::reset_session();
    mi_worker_collect::on_session_reset();
}

void WINAPI on_destroyed() {
    resync_pending.store(false, std::memory_order_release);
    reset_all_caches(Reset::destroyed);
    orig_destroyed();
}

void WINAPI on_initialized() {
    orig_initialized();
    resync_pending.store(false, std::memory_order_release);
    reset_all_caches(Reset::initialized);
}

struct Transition {
    Reset end = Reset::unwind;
#ifdef V3_PROFILE
    const decltype(join_deflate::hotjoin_clock) clock;
    std::uint64_t body{};
    explicit Transition(Reset begin) noexcept
        : clock(begin == Reset::hotjoin ? join_deflate::hotjoin_clock : nullptr) {
        const auto start = clock ? clock() : 0;
        reset_all_caches(begin);
        if (clock) {
            join_deflate::h_in.record(start, clock());
            body = clock();
        }
    }
    ~Transition() noexcept {
        const auto leave = clock ? clock() : 0;
        reset_all_caches(end);
        if (clock) {
            const auto done = clock();
            join_deflate::h_cmd.record(body, leave, end == Reset::joined);
            join_deflate::h_out.record(leave, done);
        }
    }
#else
    explicit Transition(Reset begin) noexcept { reset_all_caches(begin); }
    ~Transition() noexcept { reset_all_caches(end); }
#endif
};

bool WINAPI on_load(void* mgr, const void* path, void* cb) {
    resync_pending.store(false, std::memory_order_release);
    Transition guard(Reset::load);
    const bool ok = orig_load(mgr, path, cb);
    guard.end = ok ? Reset::loaded : Reset::load_failed;
    return ok;
}

void WINAPI on_resync(void* cmd) {
    resync_pending.store(true, std::memory_order_release);
    reset_all_caches(Reset::resync);
    orig_resync(cmd);
}

void WINAPI on_hotjoin(void* cmd) {
    // Count the whole transition, including both cache resets and exceptional unwinding.
    struct Active {
        Active() { active_hotjoins.fetch_add(1, std::memory_order_acq_rel); }
        ~Active() {
            resync_pending.store(false, std::memory_order_release);
            active_hotjoins.fetch_sub(1, std::memory_order_acq_rel);
        }
    } active;
    Transition guard(Reset::hotjoin);
    orig_hotjoin(cmd);
    guard.end = Reset::joined;
}
} // namespace

bool prepare(unsigned char* image, bool enabled) {
    if (!enabled) return true;
    if (!image) return false;
    for (const auto& hook : hooks) {
        if (std::memcmp(image + hook.rva, hook.bytes, 24) != 0) return false;
    }
    void* const detours[] = {
        reinterpret_cast<void*>(on_destroyed), reinterpret_cast<void*>(on_initialized),
        reinterpret_cast<void*>(on_load), reinterpret_cast<void*>(on_resync),
        reinterpret_cast<void*>(on_hotjoin),
    };
    void** const originals[] = {
        reinterpret_cast<void**>(&orig_destroyed), reinterpret_cast<void**>(&orig_initialized),
        reinterpret_cast<void**>(&orig_load), reinterpret_cast<void**>(&orig_resync),
        reinterpret_cast<void**>(&orig_hotjoin),
    };
    static_assert(std::size(hooks) == std::size(detours) && std::size(hooks) == std::size(originals));
    for (std::size_t i = 0; i < std::size(hooks); ++i) {
        if (MH_CreateHook(image + hooks[i].rva, detours[i], originals[i]) != MH_OK) {
            for (std::size_t j = 0; j < i; ++j) {
                MH_RemoveHook(image + hooks[j].rva);
                *originals[j] = nullptr;
            }
            return false;
        }
    }
    return true;
}
} // namespace v3::session_reset
