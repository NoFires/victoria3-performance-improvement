#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <MinHook.h>
#include <atomic>
#include <cstring>
#include "join_transfer.hpp"
#include "../diag/mp_gui_diag.hpp"
#include "../memory/join_deflate.hpp"

namespace v3::join_transfer {
namespace {
using Byte = unsigned char;
using GetConfig = const Config* (WINAPI*)(int);
using NetTick = std::uint8_t (WINAPI*)(Byte*);
using Clock = double (WINAPI*)(const void*);
GetConfig orig_config;
NetTick orig_tick;
Byte* image;
thread_local unsigned creating = 0;
std::atomic<unsigned long long> configs{}, polls{}, serializations{}, oversized{};

void observe_create(void* mgr, const void*, bool post, void*) noexcept {
    track_create(creating, mgr == image + 0x544cf90, post);
}

void observe_save(void*, void* out, bool post, bool valid) noexcept {
    join_deflate::on_serial(out, post, valid);
    if (post && valid) serializations.fetch_add(1, std::memory_order_relaxed);
}

void observe_send(void*, const void*, const void*, std::uint32_t size, std::uint8_t,
                  bool post, bool) noexcept {
    if (!post && size > 0x80000) oversized.fetch_add(1, std::memory_order_relaxed);
}

const Config* WINAPI on_config(int iface) {
    const auto* cfg = orig_config(iface);
    if (!cfg || iface != 2 || creating != 1 || __builtin_return_address(0) != image + 0x366bc65) return cfg;
    Config adjusted;
    std::memcpy(&adjusted, cfg, sizeof(adjusted));
    if (!tune(adjusted, iface, __atomic_load_n(image + 0x5c9d578, __ATOMIC_RELAXED))) return cfg;
    // The sole caller copies both fields before returning. Leave the engine presets untouched.
    thread_local Config local;
    std::memcpy(&local, &adjusted, sizeof(local));
    configs.fetch_add(1, std::memory_order_relaxed);
    return &local;
}

std::uint8_t WINAPI on_tick(Byte* session) {
    if (session && active()) {
        const void* target;
        std::memcpy(&target, session + 0x3e8, sizeof(target));
        if (!target) return orig_tick(session);
        const void* clock;
        std::memcpy(&clock, image + 0x5ca4390, sizeof(clock));
        if (clock) {
            const auto now = reinterpret_cast<Clock>(image + 0x3de6a80)(clock);
            double last;
            std::memcpy(&last, session + 0x408, sizeof(last));
            if (due(now - last)) {
                // Only the session thread owns this timestamp. The original poll replaces it.
                last = now - 0.084;
                std::memcpy(session + 0x408, &last, sizeof(last));
                polls.fetch_add(1, std::memory_order_relaxed);
            }
        }
    }
    return orig_tick(session);
}
} // namespace

bool active() noexcept {
    if (!image || __atomic_load_n(reinterpret_cast<const int*>(image + 0x544cf90 + 0x5c),
                                  __ATOMIC_RELAXED) <= 0) return false;
    const auto role = __atomic_load_n(image + 0x5c9d578, __ATOMIC_RELAXED);
    return role == 1 || role == 2;
}

std::size_t summary(char* out, std::size_t cap) noexcept {
    const auto s = join_deflate::stats();
    LARGE_INTEGER freq{};
    QueryPerformanceFrequency(&freq);
    mp_gui_diag::BufWriter w(out, cap);
    w.printf("[diag_join] gen=%llu ser=%llu fast=%llu new_keys=%llu repeat_keys=%llu bypass=%llu cfg=%llu polls=%llu oversized=%llu "
             "zip_calls=%llu bad_role=%llu bad_scope=%llu bad_gen=%llu bad_args=%llu "
             "fast_ms=%.1f fallback_ms=%.1f zip_valid=%llu zip_raw_B=%llu zip_deflate_B=%llu fresh=%llu\n",
             session_reset::generation(), serializations.load(), s.fast, s.misses, s.hits,
             s.bypass, configs.load(), polls.load(), oversized.load(),
             s.fast + s.bad_role + s.bad_scope + s.bad_gen + s.bad_args,
             s.bad_role, s.bad_scope, s.bad_gen, s.bad_args,
             mp_gui_diag::qpc_to_ms(s.fast_qpc, freq.QuadPart), mp_gui_diag::qpc_to_ms(s.fallback_qpc, freq.QuadPart),
             s.zip_valid, s.raw_bytes, s.deflate_bytes, s.fresh);
    if (s.bad_gen) {
        w.printf("[diag_join_gen] bad_gen_args=%llu", s.bad_gen_args);
        if (const auto* t = join_deflate::first_bad_gen())
            w.printf(" first=1 save=%llu pack=%llu zip=%llu roles=%u/%u/%u method=%d level=%d args_ok=%u resets=%s same_thread=%s fresh_reason=%s\n",
                     t->save, t->pack, t->zip, unsigned(t->save_role), unsigned(t->pack_role),
                     unsigned(t->zip_role), t->method, t->level, unsigned(t->valid_args), t->resets, t->same_thread, t->fresh_reason);
        else w.printf(" unavailable=1\n");
    }
    // Independent, nested maxima. Save and Pack return void, so count completions only.
    const auto epoch = mp_gui_diag::start_qpc();
    const auto stage = [&](const char* name, const join_deflate::Sample& p) {
        w.printf(" %s_n=%llu", name, p.calls);
        if (p.lost) w.printf(" %s_lost=%llu", name, p.lost);
        if (p.begin && freq.QuadPart > 0)
            w.printf(" %s_max_ms=%.1f", name, mp_gui_diag::qpc_to_ms(p.end - p.begin, freq.QuadPart));
        if (!epoch || p.begin < epoch || freq.QuadPart <= 0) return w.printf(" %s_peak_ms=na", name);
        w.printf(" %s_peak_ms=%.0f..%.0f", name, mp_gui_diag::qpc_to_ms(p.begin - epoch, freq.QuadPart),
                 mp_gui_diag::qpc_to_ms(p.end - epoch, freq.QuadPart));
    };
    w.printf("[diag_join_time] zip_fail=%llu sha_fail=%llu", s.zip.failed, s.sha.failed);
    stage("save", s.save);
    stage("pack", s.pack);
    stage("zip", s.zip);
    stage("sha", s.sha);
    const auto cmd = join_deflate::h_cmd.snapshot();
    w.printf(" h_unwind=%llu", cmd.failed);
    stage("h_in", join_deflate::h_in.snapshot());
    stage("h_cmd", cmd);
    stage("h_out", join_deflate::h_out.snapshot());
    const auto rebuild = join_deflate::h_rebuild.snapshot(), local = join_deflate::h_local.snapshot();
    stage("h_rebuild", rebuild);
    stage("h_local", local);
    if (rebuild.failed || local.failed)
        w.printf(" h_rebuild_unwind=%llu h_local_unwind=%llu", rebuild.failed, local.failed);
    w.printf("\n");
    return w.pos;
}

bool prepare(Byte* base, std::uint32_t mask) {
    constexpr auto required = mp_gui_diag::kHookHotjoinSer | mp_gui_diag::kHookXferStart | mp_gui_diag::kHookSteamSend;
    if (!base || (mask & required) != required) return false;
    constexpr session_reset::Signature checks[] = {
        {0x3668d60, "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x18\x56\x57\x41\x56\x48\x81\xec\x80\x00\x00\x00\x8b\xe9\x45"},
        {0x3677430, "\x48\x89\x5c\x24\x18\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8b\xec\x48\x81\xec\x80\x00"},
        {0x366bc60, "\xe8\xfb\xd0\xff\xff\x48\x8b\xd8\x80\x78\x08\x00\x0f\x84\xd6\x00\x00\x00\xb9\xc0\x00\x00\x00\xe8"},
        {0x366be3b, "\x8b\x43\x04\x41\x89\x87\x38\x01\x00\x00\x8b\x03\x41\x89\x87\x3c\x01\x00\x00\x49\x8b\xce\xe8\xce"},
        {0x367a33e, "\x41\xf7\xb6\x3c\x01\x00\x00\x44\x8b\xfa\x44\x8b\xe8\x49\x8d\x4e\x68\x85\xd2\x75\x28\x41\x8b\xd5"},
        {0x367c5fe, "\x8b\x81\x38\x01\x00\x00\x39\x81\xd4\x00\x00\x00\x0f\x83\xee\x02\x00\x00\x85\xd2\x0f\x8e\xe6\x00"},
        {0x3677483, "\x48\x8b\x0d\x06\xcf\x62\x02\xe8\xf1\xf5\x76\x00\xc5\xfb\x11\x87\x08\x04\x00\x00\x48\x8b\x8f\xe0"},
        {0x3de6a80, "\x40\x53\x48\x83\xec\x30\x80\x79\x10\x00\x48\x8b\xd9\xc5\xf8\x29\x74\x24\x20\xc5\xfb\x10\x71\x08"},
        {0x3677453, "\x48\x8b\x0d\x36\xcf\x62\x02\xe8\x21\xf6\x76\x00\xc5\xfb\x5c\x87\x08\x04\x00\x00\xc5\xf9\x2f\x05"},
        {0x3677467, "\xc5\xf9\x2f\x05\x11\xac\x4b\x01\x76\x26\x48\x8b\x8f\xe8\x03\x00\x00\x48\x85\xc9\x74\x06\x48\x8b"},
    };
    for (const auto& h : checks)
        if (std::memcmp(base + h.rva, h.bytes, 24)) return false;
    if (std::memcmp(base + 0x4b32080, "\x55\x55\x55\x55\x55\x55\xb5\x3f", 8)) return false;
    // V3StartTasks rolls back the entire batch before MH_EnableHook on any failure.
    if (!join_deflate::prepare(base) ||
        MH_CreateHook(base + 0x3668d60, reinterpret_cast<void*>(on_config),
                      reinterpret_cast<void**>(&orig_config)) != MH_OK ||
        MH_CreateHook(base + 0x3677430, reinterpret_cast<void*>(on_tick),
                      reinterpret_cast<void**>(&orig_tick)) != MH_OK) return false;
    image = base;
    mp_gui_diag::set_xfer_start_observer(observe_create);
    mp_gui_diag::set_hotjoin_ser_observer(observe_save);
    mp_gui_diag::set_steam_send_observer(observe_send);
    return true;
}
} // namespace v3::join_transfer
