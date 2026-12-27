#ifdef V3_PROFILE

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include "updateai_commit_probe.hpp"
#include "../scheduling/session_reset.hpp"

namespace v3::updateai_commit_probe {
namespace {

using CommitFn = void (WINAPI*)(void*, void*, const std::int32_t*, std::uint8_t);

CommitFn orig_165c660 = nullptr;
std::uintptr_t g_image_base = 0;
std::uintptr_t g_image_size = 0;
std::uint64_t g_qpf = 0;
CommitProbeTracker g_tracker{};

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

bool prepare(unsigned char* base, bool enabled) {
    if (!enabled) return true;
    if (!base) return false;

    const std::uintptr_t img_size = read_pe_image_size(base);
    if (img_size == 0) return false;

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
    return g_tracker.has_activity();
}

std::size_t format_summary(char* buf, std::size_t cap) noexcept {
    return g_tracker.format_summary(buf, cap);
}

} // namespace v3::updateai_commit_probe

#endif // V3_PROFILE
