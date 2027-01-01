#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <MinHook.h>
#include "session_reset.hpp"
#include "pace.hpp"
#include "../../framework/include/v3mf.h"
#include "../../framework/sdk/v3mf_services.h"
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
static unsigned resets[5]{};
static std::uint64_t ticks{};
static bool unwind{};
static bool load_ok{};
namespace v3::pop_set_fast { void reset_session() noexcept { ++resets[0]; ticks += 7; } }
namespace v3::supply_astar_fast { void reset_session() noexcept { ++resets[1]; } }
namespace v3::state_trades_fast { void reset_session() noexcept { ++resets[2]; } }
namespace v3::gui_cache { void reset_session() noexcept { ++resets[3]; } }
namespace v3::pace { void reset_session() noexcept { ++resets[4]; } }

namespace {
using AccessFn = void (WINAPI*)();
using CommandFn = void (WINAPI*)(void*);
constexpr auto count = std::size(sr::hooks);
alignas(4) unsigned char image[0x5c9d6d0 + 4]{};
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
    return V3MF_OK;
}
void* detours[count]{};
std::size_t fail_at = count;
unsigned created = 0;
unsigned removed = 0;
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

MH_STATUS WINAPI MH_CreateHook(void* target, void* detour, void** orig) {
    const auto i = created;
    assert(i < count && target == image + sr::hooks[i].rva && !detours[i]);
    if (i == fail_at) return MH_ERROR_UNSUPPORTED_FUNCTION;
    *orig = i < 2 ? reinterpret_cast<void*>(access_state)
                  : i == 2 ? reinterpret_cast<void*>(load) : reinterpret_cast<void*>(command);
    detours[created++] = detour;
    return MH_OK;
}

MH_STATUS WINAPI MH_RemoveHook(void* target) {
    assert(removed < created && target == image + sr::hooks[removed].rva);
    detours[removed++] = nullptr;
    return MH_OK;
}

extern "C" int V3BindFrameworkServices(const unsigned char*, v3mf_register_host_service_fn,
                                        v3mf_post_host_event_main_fn);
int main() {
    assert(V3BindFrameworkServices(nullptr, publish, post) == V3MF_EARG && !session);
    assert(V3BindFrameworkServices(image, publish, post) == V3MF_OK);
    assert(V3BindFrameworkServices(image, publish, post) == V3MF_EBUSY);
    assert(game && game->session == session && game->gui == gui);
    assert(v3perf_session_valid(session) && v3perf_gui_valid(gui) && session->is_singleplayer());
    for (auto index : {0x5c9d578, 0x5c9d6d0, 0x5c9d6d1}) {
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
    assert(sr::prepare(nullptr, false) && !sr::prepare(nullptr, true));
    for (const auto& h : sr::hooks) std::memcpy(image + h.rva, h.bytes, 24);
    for (const auto& h : sr::hooks) {
        image[h.rva + 23] ^= 1;
        assert(!sr::prepare(image, true) && !created);
        image[h.rva + 23] ^= 1;
    }
    for (fail_at = 0; fail_at < count; ++fail_at) {
        assert(!sr::prepare(image, true) && removed == fail_at && created == removed);
        created = removed = 0;
    }
    assert(sr::prepare(image, true) && created == count && sr::generation() == 1);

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
    }
    assert(notified == sr::generation());
}
