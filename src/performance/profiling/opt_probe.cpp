// Diagnostic build only (-DV3_PROFILE). Read-only probes for Directions 1-4.
// Zero heap allocations inside hooks; strict entry byte verification; unconditional forwarding.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace {
void probe_err(const char* stage, size_t rva, int status) noexcept {
    wchar_t trace[32768]{};
    const DWORD n = GetEnvironmentVariableW(L"V3PERF_TEST_TRACE", trace, 32768);
    if (!n || n >= 32768) return;
    std::wstring path = std::wstring(trace) + L".probe_err";
    if (FILE* f = _wfopen(path.c_str(), L"a")) {
        std::fprintf(f, "%s rva=0x%zx status=%d\n", stage, rva, status);
        std::fclose(f);
    }
}

using Byte = unsigned char;
using P = void*;

Byte* image = nullptr;
long long qpf = 0;

template<class T>
T load(const void* p) noexcept {
    T val;
    std::memcpy(&val, p, sizeof(val));
    return val;
}

long long qpc_now() noexcept {
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    return q.QuadPart;
}

template<size_t N>
bool matches(Byte* base, size_t rva, const char (&bytes)[N]) noexcept {
    return std::memcmp(base + rva, bytes, N - 1) == 0;
}

template<class T>
bool hook_fn(size_t rva, T wrapper, T& orig) {
    const MH_STATUS st = MH_CreateHook(image + rva, reinterpret_cast<void*>(wrapper),
                                       reinterpret_cast<void**>(&orig));
    if (st != MH_OK) {
        probe_err("create_hook", rva, static_cast<int>(st));
        return false;
    }
    return true;
}

// ---------------- Group 1: Direction 1 yield sites ----------------
constexpr size_t kYieldSiteCount = 14;
constexpr uintptr_t kYieldSites[kYieldSiteCount - 1] = {
    0x8eec4d, 0x9bbf18, 0xbce74e, 0xde16f1, 0xe6c7d2, 0xfc68a7,
    0x147be4a, 0x148027d, 0x14871aa, 0x14ea423, 0x165c77d,
    0x1480167, 0x1480316
};

struct YieldStat {
    std::atomic<unsigned long long> disabled{};
    std::atomic<unsigned long long> enabled{};
    std::atomic<unsigned long long> released{};
};
YieldStat yield_stats[kYieldSiteCount]{};

size_t yield_idx(uintptr_t ret_rva) noexcept {
    for (size_t i = 0; i < kYieldSiteCount - 1; ++i) {
        if (kYieldSites[i] == ret_rva) return i;
    }
    return kYieldSiteCount - 1;
}

void (WINAPI* orig_yield_dtor)(Byte*) = nullptr;
std::atomic<unsigned long long> dtor_active_calls{};
std::atomic<unsigned long long> dtor_active_ticks{};
std::atomic<unsigned long long> dtor_active_max_ticks{};

void update_max(std::atomic<unsigned long long>& dst, unsigned long long val) noexcept {
    auto cur = dst.load(std::memory_order_relaxed);
    while (val > cur && !dst.compare_exchange_weak(cur, val, std::memory_order_relaxed)) {}
}

void WINAPI probe_yield_dtor(Byte* p) {
    if (p && p[0] != 0) {
        const long long t0 = qpc_now();
        orig_yield_dtor(p);
        const unsigned long long dt = static_cast<unsigned long long>(std::max(0LL, qpc_now() - t0));
        dtor_active_calls.fetch_add(1, std::memory_order_relaxed);
        dtor_active_ticks.fetch_add(dt, std::memory_order_relaxed);
        update_max(dtor_active_max_ticks, dt);
        return;
    }
    orig_yield_dtor(p);
}

// ---------------- Group 2: Direction 2 map callback 83 & sub-stages ----------------
enum MapStage {
    S_MAP_TOTAL = 0,
    S_CITIES,       // 0x293f1b0
    S_MAP_3C8,      // 0x2812ed0
    S_MAP_3D0,      // 0x2926560
    S_NAVAL_MGR,    // 0x28afb20
    S_BLOCKADE,     // 0x28b4190
    S_BOMBARD,      // 0x28b4d70
    S_NAVAL_BATTLE, // 0x28b30b0
    S_NAVAL_VIS,    // 0x28b2c40
    S_FLEET_REBUILD,// 0x28ac910
    S_FLEET_UPDATE, // 0x28ac420
    S_FLEET_ANIM,   // 0x28ac570
    S_NBAT_ANIM,    // 0x28a4e40
    S_MAP_3A8,      // 0x294a110
    S_MAP_438,      // 0x28372b0
    S_MAP_440,      // 0x28b72b0
    S_MAP_428,      // 0x28d5900
    S_MAP_430,      // 0x28b81a0
    S_MAP_430B,     // 0x28b88d0
    S_UNCOVERED,    // total - direct top-level children
    S_MARKERS,      // 0x2522b70
    S_UPDATE_UI,    // 0x239d620
    S_COUNT
};

const char* const kStageNames[S_COUNT] = {
    "map_282a600", "cities_293f1b0", "map3c8_2812ed0", "map3d0_2926560",
    "naval_28afb20", "blockade_28b4190", "bombard_28b4d70", "nbattle_28b30b0",
    "navalvis_28b2c40", "fltrebuild_28ac910", "fltupdate_28ac420", "fltanim_28ac570",
    "nbatanim_28a4e40", "map3a8_294a110", "map438_28372b0", "map440_28b72b0",
    "map428_28d5900", "map430_28b81a0", "map430b_28b88d0", "uncovered",
    "markers_2522b70", "update_ui_239d620"
};

struct StageAgg {
    std::atomic<unsigned long long> calls{};
    std::atomic<unsigned long long> ticks{};
    std::atomic<unsigned long long> max_ticks{};
};
StageAgg stage_agg[S_COUNT]{};

void record_stage_agg(int id, unsigned long long dt) noexcept {
    stage_agg[id].calls.fetch_add(1, std::memory_order_relaxed);
    stage_agg[id].ticks.fetch_add(dt, std::memory_order_relaxed);
    update_max(stage_agg[id].max_ticks, dt);
}

struct FrameSnap {
    unsigned long long frame_id = 0;
    unsigned long long total = 0;
    unsigned long long ticks[S_UNCOVERED + 1]{};
    float cam_h = 0.0f;
    bool cam_valid = false;
    bool above_fleet = false;
    bool above_zoom_max = false;
};

constexpr size_t kTopFrames = 16;
SRWLOCK top_lock = SRWLOCK_INIT;
FrameSnap top_frames[kTopFrames]{};
std::atomic<unsigned long long> map_frame_seq{};
std::atomic<unsigned long long> cam_samples{};
std::atomic<unsigned long long> cam_above_fleet{};
std::atomic<unsigned long long> cam_above_zoom_max{};
std::atomic<int64_t> cam_min_h_bits{};
std::atomic<int64_t> cam_max_h_bits{};
std::atomic<bool> cam_minmax_init{};

thread_local bool in_map_frame = false;
thread_local FrameSnap cur_frame{};

void add_top_frame(const FrameSnap& snap) noexcept {
    AcquireSRWLockExclusive(&top_lock);
    size_t min_i = 0;
    for (size_t i = 1; i < kTopFrames; ++i) {
        if (top_frames[i].total < top_frames[min_i].total) min_i = i;
    }
    if (snap.total > top_frames[min_i].total) top_frames[min_i] = snap;
    ReleaseSRWLockExclusive(&top_lock);
}

void (WINAPI* orig_map)(Byte*, P, float) = nullptr;
void WINAPI probe_map(Byte* map, P view, float dt) {
    const uintptr_t ret = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) -
                          reinterpret_cast<uintptr_t>(image);
    if ((ret != 0x23d63cf && ret != 0x239e82c) || in_map_frame) {
        orig_map(map, view, dt);
        return;
    }
    FrameSnap snap{};
    snap.frame_id = map_frame_seq.fetch_add(1, std::memory_order_relaxed) + 1;
    if (map) {
        const auto* cam = load<const Byte*>(map + 0x480);
        if (cam) {
            using DirFn = float* (WINAPI*)(const void*, float*);
            auto get_dir = reinterpret_cast<DirFn>(image + 0x369ae80);
            float tmp[4]{};
            const float* d = get_dir(cam + 0x4c, tmp);
            const float cam_y = load<float>(cam + 0x44);
            const float dist = load<float>(cam + 0x4c);
            const float h = cam_y - d[1] * dist;
            if (std::isfinite(h)) {
                const float fleet_cut = load<float>(image + 0x5c412e4);
                const float zoom_cut = load<float>(image + 0x5c41eec);
                snap.cam_valid = true;
                snap.cam_h = h;
                snap.above_fleet = h > fleet_cut;
                snap.above_zoom_max = h > zoom_cut;
                cam_samples.fetch_add(1, std::memory_order_relaxed);
                if (snap.above_fleet) cam_above_fleet.fetch_add(1, std::memory_order_relaxed);
                if (snap.above_zoom_max) cam_above_zoom_max.fetch_add(1, std::memory_order_relaxed);
                const int64_t hb = static_cast<int64_t>(h * 1000.0f);
                if (!cam_minmax_init.exchange(true, std::memory_order_relaxed)) {
                    cam_min_h_bits.store(hb, std::memory_order_relaxed);
                    cam_max_h_bits.store(hb, std::memory_order_relaxed);
                } else {
                    auto mn = cam_min_h_bits.load(std::memory_order_relaxed);
                    while (hb < mn && !cam_min_h_bits.compare_exchange_weak(mn, hb, std::memory_order_relaxed)) {}
                    auto mx = cam_max_h_bits.load(std::memory_order_relaxed);
                    while (hb > mx && !cam_max_h_bits.compare_exchange_weak(mx, hb, std::memory_order_relaxed)) {}
                }
            }
        }
    }
    in_map_frame = true;
    cur_frame = snap;
    const long long t0 = qpc_now();
    orig_map(map, view, dt);
    const unsigned long long total = static_cast<unsigned long long>(std::max(0LL, qpc_now() - t0));
    in_map_frame = false;
    cur_frame.total = total;
    cur_frame.ticks[S_MAP_TOTAL] = total;
    // Direct top-level children of 0x282a600 (do NOT double-count nested naval sub-stages).
    const unsigned long long covered =
        cur_frame.ticks[S_CITIES] + cur_frame.ticks[S_MAP_3C8] + cur_frame.ticks[S_MAP_3D0] +
        cur_frame.ticks[S_NAVAL_MGR] + cur_frame.ticks[S_MAP_3A8] + cur_frame.ticks[S_MAP_438] +
        cur_frame.ticks[S_MAP_440] + cur_frame.ticks[S_MAP_428] + cur_frame.ticks[S_MAP_430] +
        cur_frame.ticks[S_MAP_430B];
    const unsigned long long uncov = total > covered ? (total - covered) : 0ULL;
    cur_frame.ticks[S_UNCOVERED] = uncov;
    record_stage_agg(S_MAP_TOTAL, total);
    record_stage_agg(S_UNCOVERED, uncov);
    add_top_frame(cur_frame);
}

template<int Id, uintptr_t RetRva, uintptr_t RangeLo, uintptr_t RangeHi, class... Args>
struct MapSub {
    static inline void (WINAPI* orig)(Args...) = nullptr;
    static void WINAPI run(Args... args) {
        const uintptr_t ret = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) -
                              reinterpret_cast<uintptr_t>(image);
        const bool match = RetRva ? (ret == RetRva) : (ret >= RangeLo && ret < RangeHi);
        if (!match) {
            orig(args...);
            return;
        }
        const long long t0 = qpc_now();
        orig(args...);
        const unsigned long long dt = static_cast<unsigned long long>(std::max(0LL, qpc_now() - t0));
        record_stage_agg(Id, dt);
        if constexpr (Id > S_MAP_TOTAL && Id < S_UNCOVERED) {
            if (in_map_frame) cur_frame.ticks[Id] += dt;
        }
    }
};

// ---------------- Group 3: Direction 3 military GUI bindings ----------------
enum GuiId {
    G_DEPLOY_FRONT = 0, // 0x1a86640
    G_DEPLOY_SEA,       // 0x1a86720
    G_NUM_STATION,      // 0x1a86810
    G_CAN_STATION,      // 0x1a86450
    G_NUM_STATION_CAP,  // 0x1a86900
    G_SHIP_TEMPLATES,   // 0x21dc230
    G_SEL_CLEAR,        // 0x2314460
    G_COUNT
};
const char* const kGuiNames[G_COUNT] = {
    "deploy_front_1a86640", "deploy_sea_1a86720", "num_station_1a86810",
    "can_station_1a86450", "num_station_cap_1a86900", "ship_templates_21dc230",
    "sel_clear_2314460"
};
StageAgg gui_agg[G_COUNT]{};

template<int Id, class R, class... Args>
struct GuiHook {
    static inline R (WINAPI* orig)(Args...) = nullptr;
    static R WINAPI run(Args... args) {
        const long long t0 = qpc_now();
        if constexpr (std::is_void_v<R>) {
            orig(args...);
            record_stage_agg_gui(Id, static_cast<unsigned long long>(std::max(0LL, qpc_now() - t0)));
        } else {
            R res = orig(args...);
            record_stage_agg_gui(Id, static_cast<unsigned long long>(std::max(0LL, qpc_now() - t0)));
            return res;
        }
    }
    static void record_stage_agg_gui(int id, unsigned long long dt) noexcept {
        gui_agg[id].calls.fetch_add(1, std::memory_order_relaxed);
        gui_agg[id].ticks.fetch_add(dt, std::memory_order_relaxed);
        update_max(gui_agg[id].max_ticks, dt);
    }
};

// ---------------- Group 4: Direction 4 VirtualAlloc & mimalloc >16 MiB ----------------
enum SizeClass {
    SC_EXACT_32M = 0,
    SC_EXACT_15_8125M,
    SC_1M_TO_4M,
    SC_4M_TO_16M,
    SC_16M_TO_64M,
    SC_GE_64M,
    SC_COUNT
};
const char* const kSizeClassNames[SC_COUNT] = {
    "exact_32M", "exact_15.8125M", "1M_4M", "4M_16M", "16M_64M", "ge_64M"
};

SizeClass classify_size(size_t sz) noexcept {
    if (sz == (32ULL << 20)) return SC_EXACT_32M;
    if (sz == 16580608ULL) return SC_EXACT_15_8125M;
    if (sz < (4ULL << 20)) return SC_1M_TO_4M;
    if (sz < (16ULL << 20)) return SC_4M_TO_16M;
    if (sz < (64ULL << 20)) return SC_16M_TO_64M;
    return SC_GE_64M;
}

struct ModEntry {
    uintptr_t base = 0;
    char name[48]{};
    unsigned long long cum_calls[SC_COUNT]{};
    unsigned long long cum_bytes[SC_COUNT]{};
    long long live_bytes[SC_COUNT]{};
};

struct LiveBlock {
    void* ptr = nullptr;
    size_t size = 0;
    uint16_t mod_idx = 0;
    uint8_t sc = 0;
    uint8_t used = 0;
};

constexpr size_t kMaxMods = 64;
constexpr size_t kLiveMask = 8191;
SRWLOCK va_lock = SRWLOCK_INIT;
ModEntry mod_table[kMaxMods]{};
size_t mod_count = 0;
LiveBlock live_table[kLiveMask + 1]{};
unsigned long long va_live_overflow = 0;
unsigned long long va_tracked_decommits = 0;
unsigned long long va_tracked_releases = 0;

size_t hash_ptr(void* p) noexcept {
    uintptr_t x = reinterpret_cast<uintptr_t>(p);
    x ^= x >> 16;
    x *= 0x7feb352dULL;
    x ^= x >> 15;
    return static_cast<size_t>(x) & kLiveMask;
}

void copy_mod_basename(HMODULE hm, char (&out)[48]) noexcept {
    wchar_t full[MAX_PATH]{};
    const DWORD n = GetModuleFileNameW(hm, full, MAX_PATH);
    if (!n || n >= MAX_PATH) {
        std::strncpy(out, "unknown", sizeof(out) - 1);
        return;
    }
    const wchar_t* base = full;
    for (DWORD i = 0; i < n; ++i) {
        if (full[i] == L'\\' || full[i] == L'/') base = full + i + 1;
    }
    size_t j = 0;
    while (base[j] && j + 1 < sizeof(out)) {
        const wchar_t ch = base[j];
        out[j] = (ch >= 32 && ch < 127) ? static_cast<char>(ch) : '?';
        ++j;
    }
    out[j] = '\0';
}

size_t resolve_mod_locked(void* caller) noexcept {
    HMODULE hm = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(caller), &hm)) {
        hm = nullptr;
    }
    const uintptr_t base = reinterpret_cast<uintptr_t>(hm);
    for (size_t i = 0; i < mod_count; ++i) {
        if (mod_table[i].base == base) return i;
    }
    if (mod_count < kMaxMods) {
        const size_t idx = mod_count++;
        mod_table[idx].base = base;
        if (hm) copy_mod_basename(hm, mod_table[idx].name);
        else std::strncpy(mod_table[idx].name, "no_module", sizeof(mod_table[idx].name) - 1);
        return idx;
    }
    return kMaxMods - 1;
}

using VirtualAllocFn = LPVOID(WINAPI*)(LPVOID, SIZE_T, DWORD, DWORD);
using VirtualFreeFn = BOOL(WINAPI*)(LPVOID, SIZE_T, DWORD);
VirtualAllocFn orig_va = nullptr;
VirtualFreeFn orig_vf = nullptr;
thread_local bool in_va_hook = false;

[[maybe_unused]] LPVOID WINAPI probe_va(LPVOID addr, SIZE_T size, DWORD alloc_type, DWORD protect) {
    if (in_va_hook) return orig_va(addr, size, alloc_type, protect);
    in_va_hook = true;
    LPVOID res = orig_va(addr, size, alloc_type, protect);
    if (res && (alloc_type & MEM_COMMIT) && size >= (1ULL << 20)) {
        void* caller = __builtin_return_address(0);
        const SizeClass sc = classify_size(size);
        AcquireSRWLockExclusive(&va_lock);
        const size_t mi = resolve_mod_locked(caller);
        mod_table[mi].cum_calls[sc]++;
        mod_table[mi].cum_bytes[sc] += size;
        // Track live block if not already tracked at same ptr
        size_t slot = hash_ptr(res);
        bool stored = false;
        for (size_t probe = 0; probe < 16; ++probe) {
            auto& e = live_table[(slot + probe) & kLiveMask];
            if (!e.used) {
                e = LiveBlock{res, size, static_cast<uint16_t>(mi), static_cast<uint8_t>(sc), 1};
                mod_table[mi].live_bytes[sc] += static_cast<long long>(size);
                stored = true;
                break;
            }
            if (e.ptr == res) {
                mod_table[e.mod_idx].live_bytes[e.sc] -= static_cast<long long>(e.size);
                e = LiveBlock{res, size, static_cast<uint16_t>(mi), static_cast<uint8_t>(sc), 1};
                mod_table[mi].live_bytes[sc] += static_cast<long long>(size);
                stored = true;
                break;
            }
        }
        if (!stored) ++va_live_overflow;
        ReleaseSRWLockExclusive(&va_lock);
    }
    in_va_hook = false;
    return res;
}

[[maybe_unused]] BOOL WINAPI probe_vf(LPVOID addr, SIZE_T size, DWORD free_type) {
    if (in_va_hook) return orig_vf(addr, size, free_type);
    in_va_hook = true;
    BOOL ok = orig_vf(addr, size, free_type);
    if (ok && addr && ((free_type & MEM_RELEASE) || (free_type & MEM_DECOMMIT))) {
        AcquireSRWLockExclusive(&va_lock);
        size_t slot = hash_ptr(addr);
        for (size_t probe = 0; probe < 16; ++probe) {
            auto& e = live_table[(slot + probe) & kLiveMask];
            if (e.used && e.ptr == addr) {
                if (free_type & MEM_RELEASE) ++va_tracked_releases;
                else ++va_tracked_decommits;
                mod_table[e.mod_idx].live_bytes[e.sc] -= static_cast<long long>(e.size);
                e.used = 0;
                e.ptr = nullptr;
                break;
            }
        }
        ReleaseSRWLockExclusive(&va_lock);
    }
    in_va_hook = false;
    return ok;
}

// mimalloc huge block (>16 MiB) caller histogram via 0x4404a20
struct MiHuge {
    size_t size_64k = 0;
    uintptr_t rva0 = 0;
    uintptr_t rva1 = 0;
    unsigned long long calls = 0;
    unsigned long long total_bytes = 0;
};
constexpr size_t kMaxMiHuge = 64;
SRWLOCK mi_lock = SRWLOCK_INIT;
MiHuge mi_table[kMaxMiHuge]{};
size_t mi_count = 0;
unsigned long long mi_overflow = 0;
using MiAllocPageFn = void* (WINAPI*)(void*, size_t, size_t);
MiAllocPageFn orig_mi_page = nullptr;
thread_local bool in_mi_hook = false;

uintptr_t to_v3_rva(void* addr) noexcept {
    const auto a = reinterpret_cast<uintptr_t>(addr);
    const auto b = reinterpret_cast<uintptr_t>(image);
    if (a >= b && a < b + 0x06000000ULL) return a - b;
    return 0;
}

void* WINAPI probe_mi_page(void* heap, size_t n, size_t align) {
    if (!in_mi_hook && n > (16ULL << 20)) {
        in_mi_hook = true;
        void* frames[6]{};
        const USHORT got = RtlCaptureStackBackTrace(1, 6, frames, nullptr);
        uintptr_t r0 = 0, r1 = 0;
        for (USHORT i = 0; i < got; ++i) {
            const uintptr_t r = to_v3_rva(frames[i]);
            if (!r) continue;
            // Skip internal mimalloc frames (>= 0x43ff000) to expose game callers when possible.
            if (r >= 0x43ff000 && r < 0x4410000) continue;
            if (!r0) r0 = r;
            else if (!r1) { r1 = r; break; }
        }
        if (!r0 && got > 0) r0 = to_v3_rva(frames[0]);
        const size_t sz64 = (n + 65535ULL) & ~65535ULL;
        AcquireSRWLockExclusive(&mi_lock);
        bool found = false;
        for (size_t i = 0; i < mi_count; ++i) {
            if (mi_table[i].size_64k == sz64 && mi_table[i].rva0 == r0 && mi_table[i].rva1 == r1) {
                mi_table[i].calls++;
                mi_table[i].total_bytes += n;
                found = true;
                break;
            }
        }
        if (!found) {
            if (mi_count < kMaxMiHuge) {
                mi_table[mi_count++] = MiHuge{sz64, r0, r1, 1, n};
            } else {
                ++mi_overflow;
            }
        }
        ReleaseSRWLockExclusive(&mi_lock);
        in_mi_hook = false;
    }
    return orig_mi_page(heap, n, align);
}

// Neither Windows API has a verified entry signature. Keep the pair disabled.
constexpr bool va_hooks_installed = false;
bool mi_hook_installed = false;

} // namespace

namespace v3::opt_probe {
void on_yield_enter(uintptr_t ret_rva, unsigned char enabled, unsigned char) noexcept {
    const size_t idx = yield_idx(ret_rva);
    if (enabled) yield_stats[idx].enabled.fetch_add(1, std::memory_order_relaxed);
    else yield_stats[idx].disabled.fetch_add(1, std::memory_order_relaxed);
}
void on_yield_after(uintptr_t ret_rva, unsigned char active) noexcept {
    if (active == 1) yield_stats[yield_idx(ret_rva)].released.fetch_add(1, std::memory_order_relaxed);
}
} // namespace v3::opt_probe

bool prepare_opt_probe(Byte* base, uint64_t) {
    LARGE_INTEGER freq;
    if (!QueryPerformanceFrequency(&freq) || freq.QuadPart <= 0) return false;
    image = base;
    qpf = freq.QuadPart;

    // Verify all signatures upfront before creating hooks.
    const bool ok =
        matches(base, 0x147bcd0, "\x48\x83\xec\x28\x80\x39\x00\x48\x89\x5c\x24\x38\x48\x8b\xd9\x0f\x84\xdb\x00\x00\x00\x48\x8b\x41") &&
        matches(base, 0x282a600, "\x48\x8b\xc4\x48\x89\x58\x10\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\x68\xa1\x48\x81") &&
        matches(base, 0x293f1b0, "\x48\x89\x5c\x24\x10\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\x6c\x24\xd9\x48\x81\xec") &&
        matches(base, 0x2812ed0, "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x55\x41\x54\x41\x55\x41\x56\x41\x57") &&
        matches(base, 0x2926560, "\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x48\x89\x74\x24\x20\x57\x41\x54\x41\x55\x41\x56\x41\x57") &&
        matches(base, 0x28afb20, "\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x56\x57\x41\x56\x48\x83\xec\x40\xc5\xf8\x29\x74\x24\x30") &&
        matches(base, 0x28b4190, "\x48\x8b\xc4\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xa8\x68\xfd\xff\xff\x48\x81") &&
        matches(base, 0x28b4d70, "\x48\x8b\xc4\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xa8\x68\xfd\xff\xff\x48\x81") &&
        matches(base, 0x28b30b0, "\x48\x8b\xc4\x48\x89\x48\x08\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\x68\x88\x48") &&
        matches(base, 0x28b2c40, "\x48\x89\x5c\x24\x18\x48\x89\x4c\x24\x08\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x83\xec") &&
        matches(base, 0x28ac910, "\x48\x8b\xc4\x48\x89\x58\x10\x48\x89\x70\x18\x48\x89\x78\x20\x55\x41\x54\x41\x55\x41\x56\x41\x57") &&
        matches(base, 0x28ac420, "\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x48\x89\x74\x24\x20\x57\x48\x83\xec\x40\x48\x8b\xf9\x0f") &&
        matches(base, 0x28ac570, "\x4c\x8b\xdc\x53\x56\x57\x41\x56\x48\x81\xec\x88\x00\x00\x00\xc5\xf8\x29\x74\x24\x70\x49\x89\x6b") &&
        matches(base, 0x294a110, "\x48\x8b\xc4\x48\x89\x48\x08\x53\x55\x56\x57\x41\x54\x41\x56\x41\x57\x48\x81\xec\xd0\x00\x00\x00") &&
        matches(base, 0x28372b0, "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x57\x48\x83\xec\x30\x48\x8b\xf1\x48\x83\xc1\x10\xc5\xf8") &&
        matches(base, 0x28b72b0, "\x48\x8b\xc4\x48\x89\x48\x08\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xa8\xe8\xfe") &&
        matches(base, 0x28d5900, "\x40\x53\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x83\xec\x68\x4c\x8b\xe9\x83\x3d\xad\xff") &&
        matches(base, 0x28b81a0, "\x48\x89\x5c\x24\x08\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xac\x24\x90\xd8\xff\xff") &&
        matches(base, 0x28b88d0, "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x41\x56\x48\x83") &&
        matches(base, 0x2522b70, "\x48\x89\x4c\x24\x08\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xac\x24\x98\xef\xff") &&
        matches(base, 0x239d620, "\x48\x8b\xc4\x48\x89\x48\x08\x55\x53\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xa8\x18\xff") &&
        matches(base, 0x1a86640, "\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x56\x57\x41\x56\x48\x83\xec\x40\x48\x8b\xd9\x33\xff\xe8") &&
        matches(base, 0x1a86720, "\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x56\x57\x41\x56\x48\x83\xec\x40\x48\x8b\xd9\x33\xff\xe8") &&
        matches(base, 0x1a86810, "\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x56\x57\x41\x56\x48\x83\xec\x40\x48\x8b\xd9\x33\xff\xe8") &&
        matches(base, 0x1a86450, "\x4c\x8b\xdc\x48\x83\xec\x38\x48\x8d\x81\x40\x06\x00\x00\x49\x89\x4b\x08\x49\x89\x4b\xf0\x4d\x8d") &&
        matches(base, 0x1a86900, "\x4c\x8b\xdc\x48\x83\xec\x38\x48\x8d\x81\x50\x06\x00\x00\x49\x89\x4b\x08\x49\x89\x4b\xf0\x4d\x8d") &&
        matches(base, 0x21dc230, "\x48\x89\x5c\x24\x10\x57\x48\x83\xec\x30\x48\x8b\xf9\x48\x8d\x99\x24\x01\x00\x00\x48\x89\x4c\x24") &&
        matches(base, 0x2314460, "\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x20\x48\x8b\x59\x08\x33\xc0\x48\x89\x01\x48\x8b\xf9\x48\x89") &&
        matches(base, 0x4404a20, "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x18\x57\x48\x83\xec\x20\x49\x8b\xd8\x48\x8b\xf9\x48\x81\xfa") &&
        matches(base, 0x369ae80, "\x48\x8b\xc4\x48\x89\x58\x08\x48\x89\x70\x10\x57\x48\x81\xec\xb0");
    if (!ok) {
        probe_err("sig_mismatch", 0, 0);
        return false;
    }

    using C_Cities = MapSub<S_CITIES, 0x282ae7f, 0, 0, P, float>;
    using C_3C8 = MapSub<S_MAP_3C8, 0x282ae95, 0, 0, P>;
    using C_3D0 = MapSub<S_MAP_3D0, 0x282aea1, 0, 0, P>;
    using C_Naval = MapSub<S_NAVAL_MGR, 0x282aebd, 0, 0, P, float>;
    using C_Block = MapSub<S_BLOCKADE, 0x28afc92, 0, 0, P>;
    using C_Bomb = MapSub<S_BOMBARD, 0x28afd01, 0, 0, P>;
    using C_NBat = MapSub<S_NAVAL_BATTLE, 0x28afd3d, 0, 0, P>;
    using C_NVis = MapSub<S_NAVAL_VIS, 0x28afd71, 0, 0, P>;
    using C_FReb = MapSub<S_FLEET_REBUILD, 0, 0x28afb20, 0x28aff1a, P>;
    using C_FUpd = MapSub<S_FLEET_UPDATE, 0, 0x28afb20, 0x28aff1a, P>;
    using C_FAni = MapSub<S_FLEET_ANIM, 0, 0x28afb20, 0x28aff1a, P, float>;
    using C_3A8 = MapSub<S_MAP_3A8, 0x282af06, 0, 0, P>;
    using C_438 = MapSub<S_MAP_438, 0x282b02e, 0, 0, P, float>;
    using C_440 = MapSub<S_MAP_440, 0x282b055, 0, 0, P>;
    using C_428 = MapSub<S_MAP_428, 0x282b091, 0, 0, P>;
    using C_430 = MapSub<S_MAP_430, 0x282b0a0, 0, 0, P>;
    using C_430B = MapSub<S_MAP_430B, 0x282b0a8, 0, 0, P>;
    using C_Mark = MapSub<S_MARKERS, 0x239e8a4, 0, 0, P, P>;
    using C_UI = MapSub<S_UPDATE_UI, 0x23dc937, 0, 0, P>;

    using G_DF = GuiHook<G_DEPLOY_FRONT, int, P>;
    using G_DS = GuiHook<G_DEPLOY_SEA, int, P>;
    using G_NS = GuiHook<G_NUM_STATION, int, P>;
    using G_CS = GuiHook<G_CAN_STATION, uint8_t, P>;
    using G_NSC = GuiHook<G_NUM_STATION_CAP, int, P>;
    using G_ST = GuiHook<G_SHIP_TEMPLATES, P, P>;
    using G_SC = GuiHook<G_SEL_CLEAR, void, P>;

    bool hooked =
        hook_fn(0x147bcd0, probe_yield_dtor, orig_yield_dtor) &&
        hook_fn(0x282a600, probe_map, orig_map) &&
        hook_fn(0x293f1b0, C_Cities::run, C_Cities::orig) &&
        hook_fn(0x2812ed0, C_3C8::run, C_3C8::orig) &&
        hook_fn(0x2926560, C_3D0::run, C_3D0::orig) &&
        hook_fn(0x28afb20, C_Naval::run, C_Naval::orig) &&
        hook_fn(0x28b4190, C_Block::run, C_Block::orig) &&
        hook_fn(0x28b4d70, C_Bomb::run, C_Bomb::orig) &&
        hook_fn(0x28b30b0, C_NBat::run, C_NBat::orig) &&
        hook_fn(0x28b2c40, C_NVis::run, C_NVis::orig) &&
        hook_fn(0x28ac910, C_FReb::run, C_FReb::orig) &&
        hook_fn(0x28ac420, C_FUpd::run, C_FUpd::orig) &&
        hook_fn(0x28ac570, C_FAni::run, C_FAni::orig) &&
        hook_fn(0x294a110, C_3A8::run, C_3A8::orig) &&
        hook_fn(0x28372b0, C_438::run, C_438::orig) &&
        hook_fn(0x28b72b0, C_440::run, C_440::orig) &&
        hook_fn(0x28d5900, C_428::run, C_428::orig) &&
        hook_fn(0x28b81a0, C_430::run, C_430::orig) &&
        hook_fn(0x28b88d0, C_430B::run, C_430B::orig) &&
        hook_fn(0x2522b70, C_Mark::run, C_Mark::orig) &&
        hook_fn(0x239d620, C_UI::run, C_UI::orig) &&
        hook_fn(0x1a86640, G_DF::run, G_DF::orig) &&
        hook_fn(0x1a86720, G_DS::run, G_DS::orig) &&
        hook_fn(0x1a86810, G_NS::run, G_NS::orig) &&
        hook_fn(0x1a86450, G_CS::run, G_CS::orig) &&
        hook_fn(0x1a86900, G_NSC::run, G_NSC::orig) &&
        hook_fn(0x21dc230, G_ST::run, G_ST::orig) &&
        hook_fn(0x2314460, G_SC::run, G_SC::orig);
    if (!hooked) return false;

    mi_hook_installed = hook_fn(0x4404a20, probe_mi_page, orig_mi_page);
    return mi_hook_installed;
}

void flush_opt_probe(const wchar_t* path) {
    if (!image || qpf <= 0) return;
    const auto to_ms = [](unsigned long long t) {
        return (static_cast<double>(t) * 1000.0) / static_cast<double>(qpf);
    };
    std::wstring tmp = std::wstring(path) + L".tmp";
    FILE* f = _wfopen(tmp.c_str(), L"w");
    if (!f) return;
    std::fprintf(f, "# opt_probe qpf=%lld va_hooks=%d mi_hook=%d\n",
                 qpf, va_hooks_installed ? 1 : 0, mi_hook_installed ? 1 : 0);

    std::fprintf(f, "\n[direction1_yields]\n");
    std::fprintf(f, "site_rva,disabled,enabled,actual_releases\n");
    for (size_t i = 0; i < kYieldSiteCount; ++i) {
        const unsigned long long d = yield_stats[i].disabled.load(std::memory_order_relaxed);
        const unsigned long long e = yield_stats[i].enabled.load(std::memory_order_relaxed);
        const unsigned long long r = yield_stats[i].released.load(std::memory_order_relaxed);
        if (i < kYieldSiteCount - 1)
            std::fprintf(f, "0x%llx,%llu,%llu,%llu\n",
                         static_cast<unsigned long long>(kYieldSites[i]), d, e, r);
        else
            std::fprintf(f, "other,%llu,%llu,%llu\n", d, e, r);
    }
    std::fprintf(f, "dtor_active_calls=%llu dtor_active_ms=%.3f dtor_active_max_ms=%.3f\n",
                 dtor_active_calls.load(std::memory_order_relaxed),
                 to_ms(dtor_active_ticks.load(std::memory_order_relaxed)),
                 to_ms(dtor_active_max_ticks.load(std::memory_order_relaxed)));

    std::fprintf(f, "\n[direction2_camera]\n");
    const float fleet_cut = load<float>(image + 0x5c412e4);
    const float zoom_cut = load<float>(image + 0x5c41eec);
    std::fprintf(f, "samples=%llu above_fleet_cutoff=%llu above_zoom_max=%llu min_h=%.3f max_h=%.3f fleet_cutoff=%.3f zoom_max_cutoff=%.3f\n",
                 cam_samples.load(std::memory_order_relaxed),
                 cam_above_fleet.load(std::memory_order_relaxed),
                 cam_above_zoom_max.load(std::memory_order_relaxed),
                 static_cast<double>(cam_min_h_bits.load(std::memory_order_relaxed)) / 1000.0,
                 static_cast<double>(cam_max_h_bits.load(std::memory_order_relaxed)) / 1000.0,
                 static_cast<double>(fleet_cut), static_cast<double>(zoom_cut));

    std::fprintf(f, "\n[direction2_stages]\n");
    std::fprintf(f, "stage,calls,total_ms,avg_ms,max_ms\n");
    for (int i = 0; i < S_COUNT; ++i) {
        const auto c = stage_agg[i].calls.load(std::memory_order_relaxed);
        const auto t = stage_agg[i].ticks.load(std::memory_order_relaxed);
        const auto m = stage_agg[i].max_ticks.load(std::memory_order_relaxed);
        const double ms = to_ms(t);
        std::fprintf(f, "%s,%llu,%.3f,%.4f,%.3f\n",
                     kStageNames[i], c, ms, c ? ms / static_cast<double>(c) : 0.0, to_ms(m));
    }

    FrameSnap snaps[kTopFrames]{};
    AcquireSRWLockShared(&top_lock);
    std::memcpy(snaps, top_frames, sizeof(snaps));
    ReleaseSRWLockShared(&top_lock);
    std::sort(snaps, snaps + kTopFrames, [](const FrameSnap& a, const FrameSnap& b) {
        return a.total > b.total;
    });
    std::fprintf(f, "\n[direction2_top_map_frames]\n");
    std::fprintf(f, "frame_id,total_ms,cam_h,above_fleet,above_zmax");
    for (int i = 1; i <= S_UNCOVERED; ++i) std::fprintf(f, ",%s", kStageNames[i]);
    std::fputc('\n', f);
    for (const auto& s : snaps) {
        if (!s.total) continue;
        std::fprintf(f, "%llu,%.3f,%.2f,%d,%d",
                     s.frame_id, to_ms(s.total), static_cast<double>(s.cam_h),
                     s.above_fleet ? 1 : 0, s.above_zoom_max ? 1 : 0);
        for (int i = 1; i <= S_UNCOVERED; ++i)
            std::fprintf(f, ",%.3f", to_ms(s.ticks[i]));
        std::fputc('\n', f);
    }

    std::fprintf(f, "\n[direction3_gui]\n");
    std::fprintf(f, "binding,calls,total_ms,max_ms\n");
    for (int i = 0; i < G_COUNT; ++i) {
        const auto c = gui_agg[i].calls.load(std::memory_order_relaxed);
        const auto t = gui_agg[i].ticks.load(std::memory_order_relaxed);
        const auto m = gui_agg[i].max_ticks.load(std::memory_order_relaxed);
        std::fprintf(f, "%s,%llu,%.3f,%.3f\n", kGuiNames[i], c, to_ms(t), to_ms(m));
    }

    std::fprintf(f, "\n[direction4_virtual_alloc]\n");
    std::fprintf(f, "module,size_class,cum_calls,cum_mib,live_mib\n");
    if (!va_hooks_installed) {
        std::fprintf(f, "# va_hooks=0 not_sampled (unverified entry signatures)\n");
    } else {
        AcquireSRWLockShared(&va_lock);
        const size_t mc = mod_count;
        const auto ovf = va_live_overflow;
        const auto rels = va_tracked_releases;
        const auto decs = va_tracked_decommits;
        for (size_t i = 0; i < mc; ++i) {
            for (int s = 0; s < SC_COUNT; ++s) {
                if (!mod_table[i].cum_calls[s]) continue;
                std::fprintf(f, "%s,%s,%llu,%.2f,%.2f\n",
                             mod_table[i].name, kSizeClassNames[s],
                             mod_table[i].cum_calls[s],
                             static_cast<double>(mod_table[i].cum_bytes[s]) / 1048576.0,
                             static_cast<double>(mod_table[i].live_bytes[s]) / 1048576.0);
            }
        }
        ReleaseSRWLockShared(&va_lock);
        std::fprintf(f, "va_live_overflow=%llu tracked_releases=%llu tracked_decommits=%llu\n",
                     ovf, rels, decs);
    }

    std::fprintf(f, "\n[direction4_mimalloc_huge]\n");
    std::fprintf(f, "size_64k_mib,caller_rva0,caller_rva1,calls,total_mib\n");
    AcquireSRWLockShared(&mi_lock);
    const size_t mic = mi_count;
    const auto mi_ovf = mi_overflow;
    MiHuge mi_copy[kMaxMiHuge]{};
    std::memcpy(mi_copy, mi_table, mic * sizeof(MiHuge));
    ReleaseSRWLockShared(&mi_lock);
    std::sort(mi_copy, mi_copy + mic, [](const MiHuge& a, const MiHuge& b) {
        return a.total_bytes > b.total_bytes;
    });
    for (size_t i = 0; i < mic; ++i) {
        std::fprintf(f, "%.2f,0x%llx,0x%llx,%llu,%.2f\n",
                     static_cast<double>(mi_copy[i].size_64k) / 1048576.0,
                     static_cast<unsigned long long>(mi_copy[i].rva0),
                     static_cast<unsigned long long>(mi_copy[i].rva1),
                     mi_copy[i].calls,
                     static_cast<double>(mi_copy[i].total_bytes) / 1048576.0);
    }
    std::fprintf(f, "mi_huge_overflow=%llu\n", mi_ovf);

    std::fclose(f);
    MoveFileExW(tmp.c_str(), path, MOVEFILE_REPLACE_EXISTING);
}
