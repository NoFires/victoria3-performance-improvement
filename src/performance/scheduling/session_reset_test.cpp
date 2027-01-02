#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <MinHook.h>
#include "session_reset.hpp"
#include "mp_state.hpp"
#include "pace.hpp"
#include "../../framework/include/v3mf.h"
#include "../../framework/sdk/v3mf_services.h"
#include "../memory/mi_worker_collect.hpp"
#include "../memory/vfs_neg_cache.hpp"
#ifdef V3_PROFILE
#include "../memory/join_deflate.hpp"
namespace jd = v3::join_deflate;
#endif
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <barrier>
#include <cassert>
#include <cstring>
#include <iterator>
#include <thread>

namespace sr = v3::session_reset;
static unsigned resets[6]{};
static std::uint64_t ticks{};
static bool unwind{};
static bool load_ok{};
namespace v3::pop_set_fast { void reset_session() noexcept { ++resets[0]; ticks += 7; } }
namespace v3::supply_astar_fast { void reset_session() noexcept { ++resets[1]; } }
namespace v3::state_trades_fast { void reset_session() noexcept { ++resets[2]; } }
namespace v3::gui_cache { void reset_session() noexcept { ++resets[3]; } }
namespace v3::mob_opt_cache { void reset_session() noexcept { ++resets[4]; } }
namespace v3::pace { void reset_session() noexcept { ++resets[5]; } }

namespace {
using AccessFn = void (WINAPI*)();
using CommandFn = void (WINAPI*)(void*);
constexpr auto count = std::size(sr::hooks);
alignas(4) unsigned char image[v3::mp_state::kRvaMpFlagAlt + 4]{};
const V3PerfSessionV1* session;
const V3PerfGuiV1* gui;
const V3PerfGameV1* game;
std::uint64_t notified = 1;
int publish(const char* name, const void* table) {
    if (!std::strcmp(name, V3PERF_SESSION_SERVICE)) session = static_cast<const V3PerfSessionV1*>(table);
    else if (!std::strcmp(name, V3PERF_GUI_SERVICE)) gui = static_cast<const V3PerfGuiV1*>(table);
    else if (!std::strcmp(name, V3PERF_GAME_SERVICE)) game = static_cast<const V3PerfGameV1*>(table);
    else assert(false);
    return V3MF_OK;
}
int post(const char* name, const void* data, size_t size) {
    assert(!std::strcmp(name, V3MF_EVENT_SESSION_RESET) && size == sizeof(V3SessionResetEventV1));
    const auto& e = *static_cast<const V3SessionResetEventV1*>(data);
    assert(e.struct_size == size && e.session_gen == session->session_gen());
    assert(e.session_gen == ++notified && e.reason == (sr::history[notified % sr::history_size].load() & 255u));
    for (auto n : resets) assert(n == notified - 1);
    assert(sr::mi_worker_resets.load(std::memory_order_acquire) == notified - 1);
    return V3MF_OK;
}
void* detours[count]{};
void** orig_slots[count]{};
bool hook_enabled[count]{};
bool hook_removed[count]{};
std::size_t fail_at = count;
std::size_t fail_enable_at = count;
std::size_t fail_disable_at = count;
MH_STATUS init_status = MH_OK;
MH_STATUS disable_status = MH_OK;
unsigned init_calls = 0;
unsigned created = 0;
unsigned removed = 0;
unsigned enabled_calls = 0;
unsigned disabled_calls = 0;

void reset_mock_hooks() {
    for (std::size_t k = 0; k < count; ++k) {
        detours[k] = nullptr;
        orig_slots[k] = nullptr;
        hook_enabled[k] = false;
        hook_removed[k] = false;
    }
    created = removed = enabled_calls = disabled_calls = 0;
}

void setup_mi_worker_collect_image() {
    namespace mwc = v3::mi_worker_collect;
    std::memcpy(image + mwc::kRvaMiCollect, mwc::kSigMiCollect, sizeof(mwc::kSigMiCollect));
    std::memcpy(image + mwc::kRvaMiHeapCollectEx, mwc::kSigMiHeapCollectEx, sizeof(mwc::kSigMiHeapCollectEx));
    std::memcpy(image + mwc::kRvaParkWorker, mwc::kSigParkWorker, sizeof(mwc::kSigParkWorker));
    // lea rdi, [_mi_stats_main]
    image[mwc::kRvaStatsPrintAnchor + 0] = 0x48;
    image[mwc::kRvaStatsPrintAnchor + 1] = 0x8D;
    image[mwc::kRvaStatsPrintAnchor + 2] = 0x3D;
    const std::int32_t stats_disp = static_cast<std::int32_t>(
        static_cast<std::int64_t>(mwc::kRvaMiStatsMain) -
        static_cast<std::int64_t>(mwc::kRvaStatsPrintAnchor + 7u));
    std::memcpy(image + mwc::kRvaStatsPrintAnchor + 3u, &stats_disp, sizeof(stats_disp));
    // xor rax, [cookie_key]
    image[mwc::kRvaCookieAnchor + 3] = 0x48;
    image[mwc::kRvaCookieAnchor + 4] = 0x33;
    image[mwc::kRvaCookieAnchor + 5] = 0x05;
    const std::int32_t cookie_disp = static_cast<std::int32_t>(
        static_cast<std::int64_t>(mwc::kRvaCookieKey) -
        static_cast<std::int64_t>(mwc::kRvaCookieAnchor + 3u + 7u));
    std::memcpy(image + mwc::kRvaCookieAnchor + 6u, &cookie_disp, sizeof(cookie_disp));
    auto write_opt = [](int idx, int val, int init, std::uintptr_t name_rva) {
        unsigned char* e = image + mwc::kRvaOptionsTable + static_cast<std::size_t>(idx) * 32u;
        const std::uint64_t name_ptr = reinterpret_cast<std::uintptr_t>(image) + name_rva;
        std::memcpy(e + 0, &val, sizeof(val));
        std::memcpy(e + 4, &init, sizeof(init));
        std::memcpy(e + 8, &idx, sizeof(idx));
        std::memcpy(e + 16, &name_ptr, sizeof(name_ptr));
    };
    write_opt(mwc::kOptDecommitDelay, 10, 2, mwc::kRvaNameDecommitDelay);
    write_opt(mwc::kOptSegmentDecommitDelay, 100, 2, mwc::kRvaNameSegmentDecommitDelay);
    write_opt(mwc::kOptDecommitExtendDelay, 1, 0, mwc::kRvaNameDecommitExtendDelay);
}
void WINAPI access_state() {}
void WINAPI command(void* cmd) {
    assert(cmd == image);
    const auto gen = sr::generation();
    const auto event = sr::history[gen % sr::history_size].load();
    assert((event >> 40) == gen && static_cast<std::uint32_t>(event >> 8) == GetCurrentThreadId());
    assert(sr::active_hotjoins.load() == ((event & 255u) == 'H' ? 1u : 0u));
    if ((event & 255u) == 'R') assert(sr::resync_pending.load());
    ticks += 300;
    if (unwind) throw 1;
}
bool WINAPI load(void* mgr, const void* path, void* cb) {
    assert(mgr == image && path == image + 1 && cb == image + 2);
    assert(!sr::resync_pending.load());
    if (unwind) throw 1;
    const auto before = sr::generation();
    reinterpret_cast<AccessFn>(detours[0])();
    reinterpret_cast<AccessFn>(detours[1])();
    assert(sr::generation() == before + 2);
    return load_ok;
}
} // namespace

MH_STATUS WINAPI MH_Initialize() {
    ++init_calls;
    return init_status;
}

MH_STATUS WINAPI MH_CreateHook(void* target, void* detour, void** orig) {
    const auto i = created;
    assert(i < count && target == image + sr::hooks[i].rva && !detours[i]);
    if (i == fail_at) return MH_ERROR_UNSUPPORTED_FUNCTION;
    *orig = i < 2 ? reinterpret_cast<void*>(access_state)
                  : i == 2 ? reinterpret_cast<void*>(load) : reinterpret_cast<void*>(command);
    orig_slots[i] = orig;
    detours[created++] = detour;
    return MH_OK;
}

MH_STATUS WINAPI MH_EnableHook(void* target) {
    // Standalone install must NEVER pass MH_ALL_HOOKS (nullptr).
    assert(target != MH_ALL_HOOKS);
    const auto i = enabled_calls;
    assert(i < count && target == image + sr::hooks[i].rva && detours[i] && !hook_enabled[i]);
    if (i == fail_enable_at) return MH_ERROR_MEMORY_PROTECT;
    hook_enabled[i] = true;
    ++enabled_calls;
    return MH_OK;
}

MH_STATUS WINAPI MH_DisableHook(void* target) {
    assert(target != MH_ALL_HOOKS);
    const auto i = disabled_calls;
    assert(i < enabled_calls && target == image + sr::hooks[i].rva && hook_enabled[i]);
    ++disabled_calls;
    if (i == fail_disable_at) return MH_ERROR_MEMORY_PROTECT;
    hook_enabled[i] = false;
    return disable_status;
}

MH_STATUS WINAPI MH_RemoveHook(void* target) {
    std::size_t idx = count;
    for (std::size_t k = 0; k < count; ++k) {
        if (target == image + sr::hooks[k].rva) { idx = k; break; }
    }
    assert(idx < count && detours[idx] && !hook_enabled[idx] && !hook_removed[idx]);
    detours[idx] = nullptr;
    hook_removed[idx] = true;
    ++removed;
    return MH_OK;
}

extern "C" int V3BindFrameworkServices(const unsigned char*, v3mf_register_host_service_fn,
                                        v3mf_post_host_event_main_fn);
extern "C" BOOL WINAPI V3EnsureCoreServices(unsigned char*);
int main() {
    assert(V3BindFrameworkServices(nullptr, publish, post) == V3MF_EARG && !session);
    assert(V3BindFrameworkServices(image, publish, post) == V3MF_OK);
    assert(V3BindFrameworkServices(image, publish, post) == V3MF_EBUSY);
    assert(game && game->session == session && game->gui == gui);
    assert(v3perf_session_valid(session) && v3perf_gui_valid(gui) && session->is_singleplayer());
    for (auto index : {v3::mp_state::kRvaMpRole, v3::mp_state::kRvaMpFlagAlt,
                       v3::mp_state::kRvaMpFlagAlt + 1u}) {
        image[index] = 1;
        assert(!session->is_singleplayer());
        image[index] = 0;
    }
    const auto epoch = gui->gui_dirty_epoch();
    gui->mark_gui_dirty();
    assert(gui->gui_dirty_epoch() == epoch + 1);
    const auto cache = v3::vfs_neg_cache::g_cache_epoch.load();
    game->invalidate_vfs_neg_cache();
    assert(v3::vfs_neg_cache::g_cache_epoch.load() == cache + 1);

    // Prepare real mi_worker_collect (6th internal session_reset callback).
    setup_mi_worker_collect_image();
    assert(v3::mi_worker_collect::prepare(image, true) && v3::mi_worker_collect::active());

    assert(!sr::is_installed());
    assert(sr::prepare(nullptr, false) && !sr::prepare(nullptr, true));
    assert(!sr::install_standalone(nullptr) && !sr::is_installed());
    for (const auto& h : sr::hooks) std::memcpy(image + h.rva, h.bytes, 24);
    for (const auto& h : sr::hooks) {
        image[h.rva + 23] ^= 1;
        assert(!sr::prepare(image, true) && !created);
        image[h.rva + 23] ^= 1;
    }
    for (fail_at = 0; fail_at < count; ++fail_at) {
        assert(!sr::prepare(image, true) && removed == fail_at && created == removed);
        reset_mock_hooks();
    }
    fail_at = count;

    // install_standalone: MH_Initialize failure must fail closed without creating hooks.
    init_status = MH_ERROR_MEMORY_ALLOC;
    assert(!sr::install_standalone(image) && !sr::is_installed() && created == 0 && enabled_calls == 0);

    // install_standalone: partial MH_EnableHook failure rolls back ONLY the 5 session hooks.
    init_status = MH_OK;
    for (fail_enable_at = 0; fail_enable_at < count; ++fail_enable_at) {
        assert(!sr::install_standalone(image) && !sr::is_installed());
        assert(created == count && enabled_calls == fail_enable_at);
        assert(disabled_calls == fail_enable_at && removed == count);
        for (std::size_t k = 0; k < count; ++k) {
            assert(hook_removed[k] && orig_slots[k] && *orig_slots[k] == nullptr);
        }
        reset_mock_hooks();
    }

    // install_standalone: MH_ERROR_DISABLED is treated as safely disabled and removed.
    fail_enable_at = 2;
    disable_status = MH_ERROR_DISABLED;
    fail_disable_at = count;
    assert(!sr::install_standalone(image) && !sr::is_installed());
    assert(created == count && enabled_calls == 2 && disabled_calls == 2 && removed == count);
    for (std::size_t k = 0; k < count; ++k) {
        assert(hook_removed[k] && orig_slots[k] && *orig_slots[k] == nullptr);
    }
    disable_status = MH_OK;
    reset_mock_hooks();

    // install_standalone: if MH_DisableHook fails on an already-enabled hook (slot 1),
    // its trampoline and orig pointer MUST be retained (never removed or nulled), while
    // disabled (slot 0) and never-enabled (slots 2..4) hooks are still removed and nulled.
    fail_enable_at = 2;
    fail_disable_at = 1;
    assert(!sr::install_standalone(image) && !sr::is_installed());
    assert(created == count && enabled_calls == 2 && disabled_calls == 2 && removed == count - 1);
    assert(hook_enabled[1] && !hook_removed[1] && detours[1] != nullptr);
    assert(orig_slots[1] && *orig_slots[1] == reinterpret_cast<void*>(access_state));
    for (std::size_t k = 0; k < count; ++k) {
        if (k == 1) continue;
        assert(!hook_enabled[k] && hook_removed[k] && detours[k] == nullptr);
        assert(orig_slots[k] && *orig_slots[k] == nullptr);
    }
    *orig_slots[1] = nullptr;
    fail_disable_at = count;
    fail_enable_at = count;
    reset_mock_hooks();

    // install_standalone: tolerate MH_ERROR_ALREADY_INITIALIZED and enable all 5 individually.
    init_status = MH_ERROR_ALREADY_INITIALIZED;
    assert(sr::install_standalone(image) && sr::is_installed());
    assert(created == count && enabled_calls == count && disabled_calls == 0 && removed == 0);
    // Idempotency: repeated install_standalone / V3EnsureCoreServices / prepare must be no-ops.
    const unsigned saved_init = init_calls;
    assert(sr::install_standalone(image));
    assert(V3EnsureCoreServices(image) == TRUE);
    assert(sr::prepare(image, true));
    assert(init_calls == saved_init && created == count && enabled_calls == count && removed == 0);
    assert(sr::generation() == 1);

    std::barrier sync(5);
    std::thread workers[4];
    for (auto& worker : workers) worker = std::thread([&] {
        thread_local std::uint64_t seen = 1;
        v3::pace::WarmupTracker warmup;
        assert(!sr::changed(seen));
        assert(!warmup.update_and_ready(true, true, false, 100));
        assert(warmup.update_and_ready(true, true, false, 196));
        sync.arrive_and_wait();
        sync.arrive_and_wait();
        if (sr::changed(seen)) warmup.reset();
        assert(!warmup.update_and_ready(true, true, false, 196));
        assert(seen == 8 && !sr::changed(seen));
    });
    sync.arrive_and_wait();
    assert(!reinterpret_cast<decltype(&load)>(detours[2])(image, image + 1, image + 2));
    assert(sr::generation() == 5);
    const auto resync = reinterpret_cast<CommandFn>(detours[3]);
    resync(image);
    assert(sr::resync_pending.load());
    reinterpret_cast<CommandFn>(detours[4])(image);
    assert(sr::generation() == 8 && !sr::active_hotjoins.load() && !sr::resync_pending.load());
    constexpr unsigned char sequence[] = "LDIFRHh"; // Load failed after Destroy/Init, resync, hotjoin.
    for (std::uint64_t gen = 2; gen <= 8; ++gen) {
        const auto event = sr::history[gen % sr::history_size].load();
        assert((event >> 40) == gen && (event & 255u) == sequence[gen - 2]);
        assert(static_cast<std::uint32_t>(event >> 8) == GetCurrentThreadId());
    }
    for (const auto n : resets) assert(n == 7);
    assert(sr::mi_worker_resets.load(std::memory_order_acquire) == 7);
    sync.arrive_and_wait();
    for (auto& worker : workers) worker.join();
    const auto hotjoin = reinterpret_cast<CommandFn>(detours[4]);
    std::thread(hotjoin, image).join();
    const auto joined = sr::history[sr::generation() % sr::history_size].load();
    assert((joined & 255u) == 'h' && static_cast<std::uint32_t>(joined >> 8) != GetCurrentThreadId());
    assert(!sr::active_hotjoins.load());
#ifdef V3_PROFILE
    assert(!jd::hotjoin_clock && !jd::h_in.calls && !jd::h_cmd.calls && !jd::h_out.calls);
    jd::hotjoin_clock = []() noexcept { return ticks; };
    assert(!reinterpret_cast<decltype(&load)>(detours[2])(image, image + 1, image + 2));
    assert(!jd::h_in.calls && !jd::h_cmd.calls && !jd::h_out.calls);
    ticks = 100;
    hotjoin(image);
    const auto in = jd::h_in.snapshot(), cmd = jd::h_cmd.snapshot(), out = jd::h_out.snapshot();
    assert(in.calls == 1 && in.begin == 100 && in.end == 107);
    assert(cmd.calls == 1 && !cmd.failed && cmd.begin == 107 && cmd.end == 407);
    assert(out.calls == 1 && out.begin == 407 && out.end == 414);
#endif
    resync(image);
    const auto before = sr::generation();
    unwind = true;
    try { hotjoin(image); assert(false); } catch (int) {}
    assert(sr::generation() == before + 2);
    for (const auto n : resets) assert(n == before + 1);
    assert(sr::mi_worker_resets.load(std::memory_order_acquire) == before + 1);
#ifdef V3_PROFILE
    assert(jd::h_in.calls == 2 && jd::h_cmd.calls == 2 && jd::h_out.calls == 2);
    assert(jd::h_cmd.failed == 1);
#endif
    assert(!sr::active_hotjoins.load() && !sr::resync_pending.load());
    assert((sr::history[sr::generation() % sr::history_size].load() & 255u) == 'U');

    // A resync can be abandoned before hotjoin. No subsequent session may inherit it.
    unwind = false;
    for (int i : {0, 1}) {
        resync(image);
        reinterpret_cast<AccessFn>(detours[i])();
        assert(!sr::resync_pending.load());
    }
    const auto load_game = reinterpret_cast<decltype(&load)>(detours[2]);
    for (char end : {'l', 'F', 'U'}) {
        resync(image);
        auto seen = sr::generation();
        load_ok = end == 'l';
        unwind = end == 'U';
        try {
            assert(load_game(image, image + 1, image + 2) == load_ok && !unwind);
        } catch (int) { assert(unwind); }
        assert(sr::generation() == seen + (unwind ? 2 : 4));
        assert(sr::changed(seen) && !sr::changed(seen) && !sr::resync_pending.load());
        assert((sr::history[seen % sr::history_size].load() & 255u) == static_cast<unsigned>(end));
        for (const auto n : resets) assert(n == seen - 1);
        assert(sr::mi_worker_resets.load(std::memory_order_acquire) == seen - 1);
    }
    assert(notified == sr::generation());
    assert(v3::mi_worker_collect::active());
}
