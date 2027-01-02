#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <MinHook.h>
#include <cstring>
#include <iterator>
#include "session_reset.hpp"
#include "mp_state.hpp"
#include "../../framework/include/v3mf.h"
#include "../../framework/sdk/v3mf_services.h"
#include "../gui/gui_update_fast.hpp"
#include "../memory/vfs_neg_cache.hpp"
#ifdef V3_PROFILE
#include "../memory/join_deflate.hpp"
#endif

namespace v3::pop_set_fast { void reset_session() noexcept; }
namespace v3::supply_astar_fast { void reset_session() noexcept; }
namespace v3::state_trades_fast { void reset_session() noexcept; }
namespace v3::gui_cache { void reset_session() noexcept; }
namespace v3::mob_opt_cache { void reset_session() noexcept; }
namespace v3::pace { void reset_session() noexcept; }
namespace v3::mi_worker_collect { void on_session_reset() noexcept; }

namespace v3::session_reset {
namespace {
const unsigned char* game_image = nullptr;
std::atomic<v3mf_post_host_event_main_fn> post_reset{};
SRWLOCK install_lock = SRWLOCK_INIT;
std::atomic<bool> standalone_installed{false};

uint8_t mp_role() noexcept {
    return mp_state::role_relaxed(game_image);
}
uint8_t mp_flag_alt() noexcept {
    return mp_state::flag_alt_relaxed(game_image);
}
int is_singleplayer() noexcept { return mp_state::is_singleplayer(game_image) ? 1 : 0; }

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
    mob_opt_cache::reset_session();
    pace::reset_session();
    mi_worker_collect::on_session_reset();
    mi_worker_resets.fetch_add(1, std::memory_order_release);
    if (auto post = post_reset.load(std::memory_order_acquire)) {
        const V3SessionResetEventV1 event{sizeof(event), static_cast<uint32_t>(why), gen};
        post(V3MF_EVENT_SESSION_RESET, &event, sizeof(event));
    }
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

// The validated engine supplies the image once, before publishing these tables.
extern "C" __declspec(dllexport) int V3BindFrameworkServices(
    const unsigned char* image, v3mf_register_host_service_fn publish, v3mf_post_host_event_main_fn post) {
    if (!image || !publish || !post) return V3MF_EARG;
    if (game_image) return V3MF_EBUSY;
    game_image = image;
    static const V3PerfSessionV1 session{sizeof(session), 1, generation, mp_role, mp_flag_alt, is_singleplayer};
    static const V3PerfGuiV1 gui{sizeof(gui), 1, gui_update_fast::mark_gui_dirty, gui_update_fast::gui_dirty_epoch};
    static const V3PerfGameV1 game{sizeof(game), 1, &session, &gui, vfs_neg_cache::invalidate_vfs_neg_cache};
    int rc = publish(V3PERF_SESSION_SERVICE, &session);
    if (rc != V3MF_OK) return rc;
    post_reset.store(post, std::memory_order_release);
    rc = publish(V3PERF_GUI_SERVICE, &gui);
    return rc == V3MF_OK ? publish(V3PERF_GAME_SERVICE, &game) : rc;
}

bool prepare(unsigned char* image, bool enabled) {
    if (!enabled) return true;
    if (standalone_installed.load(std::memory_order_acquire)) return true;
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

bool is_installed() noexcept {
    return standalone_installed.load(std::memory_order_acquire);
}

bool install_standalone(unsigned char* image) noexcept {
    if (standalone_installed.load(std::memory_order_acquire)) return true;
    if (!image) return false;
    AcquireSRWLockExclusive(&install_lock);
    if (standalone_installed.load(std::memory_order_acquire)) {
        ReleaseSRWLockExclusive(&install_lock);
        return true;
    }
    const MH_STATUS init_st = MH_Initialize();
    if (init_st != MH_OK && init_st != MH_ERROR_ALREADY_INITIALIZED) {
        ReleaseSRWLockExclusive(&install_lock);
        return false;
    }
    if (!prepare(image, true)) {
        ReleaseSRWLockExclusive(&install_lock);
        return false;
    }
    void** const originals[] = {
        reinterpret_cast<void**>(&orig_destroyed), reinterpret_cast<void**>(&orig_initialized),
        reinterpret_cast<void**>(&orig_load), reinterpret_cast<void**>(&orig_resync),
        reinterpret_cast<void**>(&orig_hotjoin),
    };
    static_assert(std::size(hooks) == std::size(originals));
    // Enable ONLY the 5 session hooks individually; NEVER call MH_EnableHook(MH_ALL_HOOKS).
    for (std::size_t i = 0; i < std::size(hooks); ++i) {
        const MH_STATUS en_st = MH_EnableHook(image + hooks[i].rva);
        if (en_st != MH_OK && en_st != MH_ERROR_ENABLED) {
            bool can_remove[std::size(hooks)]{};
            for (std::size_t j = 0; j < std::size(hooks); ++j) can_remove[j] = true;
            for (std::size_t j = 0; j < i; ++j) {
                const MH_STATUS dis_st = MH_DisableHook(image + hooks[j].rva);
                can_remove[j] = (dis_st == MH_OK || dis_st == MH_ERROR_DISABLED);
            }
            for (std::size_t j = 0; j < std::size(hooks); ++j) {
                // Retain trampoline and orig pointer if disabling an active hook failed
                // (V3MF_HOOK_RETAINED safety rule: never null orig while detour is live).
                if (can_remove[j]) {
                    MH_RemoveHook(image + hooks[j].rva);
                    *originals[j] = nullptr;
                }
            }
            ReleaseSRWLockExclusive(&install_lock);
            return false;
        }
    }
    standalone_installed.store(true, std::memory_order_release);
    ReleaseSRWLockExclusive(&install_lock);
    return true;
}

extern "C" __declspec(dllexport) BOOL WINAPI V3EnsureCoreServices(unsigned char* image) noexcept {
    return install_standalone(image) ? TRUE : FALSE;
}
} // namespace v3::session_reset
