#ifdef V3_PROFILE

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include "updateai_phases.hpp"
#include "../scheduling/mp_state.hpp"
#include "../scheduling/session_reset.hpp"

namespace v3::updateai_commit_probe {
namespace {

using CommitFn = void (WINAPI*)(void*, void*, const std::int32_t*, std::uint8_t);

CommitFn orig_165c660 = nullptr;
std::uintptr_t g_image_base = 0;
std::uintptr_t g_image_size = 0;
std::uint64_t g_qpf = 0;
CommitProbeTracker g_tracker{};

namespace phases = v3::updateai_phases;
phases::Tracker timings;
bool phases_enabled = false;
void (WINAPI* orig_prep)(void*, void*) = nullptr;
void (WINAPI* orig_worker)(void*, void*, void*, void*) = nullptr;
void* (WINAPI* orig_action)(void*, void*, void*, void*) = nullptr;
void (WINAPI* orig_join)(unsigned char*) = nullptr;
void (WINAPI* orig_wait)(void*) = nullptr;

thread_local bool tl_in_commit = false;
thread_local CommitTargetSample tl_flush_buf[kFlushChunkCap]{};

template <std::size_t N>
bool matches(const unsigned char* base, std::size_t rva, const char (&bytes)[N]) noexcept {
    return std::memcmp(base + rva, bytes, N - 1) == 0;
}

std::uintptr_t read_pe_image_size(const unsigned char* base) noexcept {
    if (!base) return 0;
    if (base[0] != 'M' || base[1] != 'Z') return 0;
    const std::uint32_t pe_off = load_u<std::uint32_t>(base + 0x3cu);
    if (pe_off < 0x40u) return 0;
    const auto* pe = base + pe_off;
    if (pe[0] != 'P' || pe[1] != 'E' || pe[2] != 0 || pe[3] != 0) return 0;
    const auto* opt = pe + 24;
    const std::uint16_t magic = load_u<std::uint16_t>(opt);
    if (magic != 0x20bu && magic != 0x10bu) return 0;
    return static_cast<std::uintptr_t>(load_u<std::uint32_t>(opt + 56));
}

std::int64_t qpc_now_us() noexcept {
    LARGE_INTEGER li{};
    if (!g_qpf || !QueryPerformanceCounter(&li) || li.QuadPart <= 0) return -1;
    return static_cast<std::int64_t>(
        (static_cast<long double>(li.QuadPart) * 1000000.0L) / static_cast<long double>(g_qpf));
}

std::uint64_t cur_session_gen() noexcept {
    return v3::session_reset::generation();
}

long long ticks() noexcept {
    LARGE_INTEGER t{};
    return QueryPerformanceCounter(&t) ? t.QuadPart : 0;
}

phases::Stamp stamp() noexcept {
    const auto* base = reinterpret_cast<const unsigned char*>(g_image_base);
    const auto gen = cur_session_gen();
    const auto role = v3::mp_state::role_acquire(base);
    if (role != 1 && role != 2) return {};
    const auto* app = load_u<const unsigned char*>(base + 0x5c70d70);
    const auto* logic = app ? load_u<const unsigned char*>(app + 0x608) : nullptr;
    return {logic ? load_u<int>(logic + 8) : 0, role, gen};
}

void WINAPI time_prep(void* a, void* b) {
    timings.time(phases::prep, [&] { orig_prep(a, b); }, ticks);
}

void WINAPI time_worker(void* a, void* b, void* c, void* d) {
    timings.time(phases::worker, [&] { orig_worker(a, b, c, d); }, ticks);
}

void* WINAPI time_action(void* a, void* b, void* c, void* d) {
    auto* actions = phases::local.actions;
    if (!actions || reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) != g_image_base + 0x16e1ec8)
        return orig_action(a, b, c, d);
    const auto id = a ? load_u<int>(static_cast<unsigned char*>(a) + kOffTargetActionId) : -1;
    const auto start = ticks();
    void* result = orig_action(a, b, c, d);
    actions->add(id, start, ticks());
    return result;
}

void WINAPI time_commit(void* a, void* b, const std::int32_t* range, std::uint8_t last) {
    timings.time(phases::commit, [&] { orig_165c660(a, b, range, last); }, ticks);
}

void WINAPI time_join(unsigned char* group) {
    timings.time(phases::join, [&] { orig_join(group); }, ticks);
}

void WINAPI time_wait(void* handle) {
    timings.time(phases::wait, [&] { orig_wait(handle); }, ticks);
}

void WINAPI on_165c660(void* rcx, void* rdx, const std::int32_t* r8, std::uint8_t r9b) {
    if (tl_in_commit) {
        g_tracker.record_invalid();
        orig_165c660(rcx, rdx, r8, r9b);
        return;
    }
    struct ReentryGuard {
        ReentryGuard() noexcept { tl_in_commit = true; }
        ~ReentryGuard() noexcept { tl_in_commit = false; }
    } guard;

    dispatch_commit_range(rcx, rdx, r8, r9b, g_image_base, g_image_size,
                          g_tracker, tl_flush_buf, kFlushChunkCap,
                          orig_165c660, &qpc_now_us, &cur_session_gen);
}

} // namespace

static bool commit_signature(const unsigned char* base) {
    if (!matches(base, kRvaFn165c660, kSigFn165c660) ||
        !matches(base, kRvaLoop165c6b0, kSigLoop165c6b0) ||
        !matches(base, kRvaEpilog165c808, kSigEpilog165c808) ||
        !matches(base, kRvaThunk16e1f70, kSigThunk16e1f70) ||
        !matches(base, kRvaCall165c6f1, kSigCall165c6f1) ||
        !matches(base, kRvaCall165c716, kSigCall165c716) ||
        !matches(base, kRvaCall165c73c, kSigCall165c73c) ||
        !matches(base, kRvaCall165c778, kSigCall165c778)) {
        return false;
    }

    return true;
}

bool prepare_phases(unsigned char* base, std::size_t size, std::uint64_t mode) {
    phases_enabled = false;
    if (!phases::selected(mode, mp_unlock::mask(), mp_unlock::probe_enabled())) return true;
    LARGE_INTEGER freq{};
    if (!base || size <= v3::mp_state::kRvaMpRole || !QueryPerformanceFrequency(&freq) || freq.QuadPart <= 0 ||
        !commit_signature(base) ||
        !matches(base, 0x165c4c0, "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x57\x41\x56\x41\x57\x48\x83\xec\x60") ||
        !matches(base, 0x16e1e40, "\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x56\x57\x41\x56\x48\x83\xec\x60\x41\x8b\x18\x48\x8b\xf2") ||
        !matches(base, 0x16e1ec3, "\xe8\xb8\x75\xf3\xff") ||
        !matches(base, 0x16194d3, "\x49\x63\x47\x0c\x83\xf8\x39") ||
        !matches(base, 0x1619480, "\x48\x8b\xc4\x48\x89\x58\x10\x48\x89\x70\x18\x48\x89\x78\x20\x48\x89\x48\x08\x55\x41\x54\x41\x55") ||
        !matches(base, 0x3e1fd90, "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x57\x48\x83\xec\x20\x48\x8b\x79\x08\x48\x8d\x71\x08\x48") ||
        !matches(base, 0x237d440, "\x40\x53\x48\x83\xec\x20\x48\x8b\x59\x18\x48\x85\xdb\x74\x73\x8b\x43\x60\x83\xf8\x02\x74\x6b\x33"))
        return false;

    g_image_base = reinterpret_cast<std::uintptr_t>(base);
    g_qpf = static_cast<std::uint64_t>(freq.QuadPart);
    const auto install = [base](std::uintptr_t rva, auto fn, auto& orig) {
        return MH_CreateHook(base + rva, reinterpret_cast<void*>(fn), reinterpret_cast<void**>(&orig)) == MH_OK;
    };
    // The caller rolls back the entire pending hook set on failure.
    phases_enabled = install(0x165c4c0, time_prep, orig_prep) &&
                     install(0x16e1e40, time_worker, orig_worker) &&
                     install(0x1619480, time_action, orig_action) &&
                     install(kRvaFn165c660, time_commit, orig_165c660) &&
                     install(0x3e1fd90, time_join, orig_join) &&
                     install(0x237d440, time_wait, orig_wait);
    return phases_enabled;
}

void time_ai_task(void* logic, const unsigned char* task, void (*orig)(void*, const unsigned char*)) {
    if (!phases_enabled) return orig(logic, task);
    timings.task([&] { orig(logic, task); }, ticks, stamp);
}

bool prepare(unsigned char* base, bool enabled) {
    if (!enabled) return true;
    if (!base || phases_enabled) return false;
    const std::uintptr_t img_size = read_pe_image_size(base);
    if (img_size == 0 || !commit_signature(base)) return false;
    LARGE_INTEGER freq{};
    if (!QueryPerformanceFrequency(&freq) || freq.QuadPart <= 0) return false;

    g_image_base = reinterpret_cast<std::uintptr_t>(base);
    g_image_size = img_size;
    g_qpf = static_cast<std::uint64_t>(freq.QuadPart);
    g_tracker.reset();

    if (MH_CreateHook(base + kRvaFn165c660,
                      reinterpret_cast<void*>(on_165c660),
                      reinterpret_cast<void**>(&orig_165c660)) != MH_OK) {
        return false;
    }
    return true;
}

bool has_activity() noexcept {
    return phases_enabled || g_tracker.has_activity();
}

std::size_t format_summary(char* buf, std::size_t cap) noexcept {
    if (phases_enabled) return timings.format(buf, cap, g_qpf);
    return g_tracker.format_summary(buf, cap);
}

} // namespace v3::updateai_commit_probe

#endif // V3_PROFILE
