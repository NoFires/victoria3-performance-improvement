#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace v3::debug_mesh_skip {

// Verified Victoria 3 1.15.3 RVAs (base 0x140000000).
inline constexpr std::uintptr_t kRvaMeshTypeVtable = 0x4af8ba8u;
inline constexpr std::size_t kMeshTypeLoadVslot = 6u;
inline constexpr std::uintptr_t kRvaMeshTypeLoad = 0x3b03490u;

inline constexpr std::uintptr_t kRvaMeshObjectVtable = 0x4af9218u;
inline constexpr std::uintptr_t kRvaMeshObjectCtor = 0x3afe560u;
inline constexpr std::size_t kMeshObjectCtorVtLeaOff = 0x71u;

// CMeshType layout offsets (1.15.3).
inline constexpr std::size_t kMeshNameOff = 0x08u;         // MSVC std::string
inline constexpr std::size_t kMeshTypeIdOff = 0x34u;       // uint32_t (0x180 = pdxmesh)
inline constexpr std::size_t kMeshLoadedCountOff = 0x4cu;  // int32_t (!= 0 => loaded)
inline constexpr std::size_t kMeshPathOff = 0x198u;        // MSVC std::string
inline constexpr std::uint32_t kPdxMeshTypeId = 0x180u;

inline constexpr std::size_t kMaxStringLen = 512u;
inline constexpr std::size_t kMaxMsvcStringCap = 4096u;
inline constexpr std::size_t kTableCap = 1024u;
inline constexpr std::size_t kTableMaxLoad = (kTableCap * 3u) / 4u;
inline constexpr std::uint32_t kWaitTimeoutMs = 60000u;

static_assert((kTableCap & (kTableCap - 1u)) == 0u, "kTableCap must be a power of two");

struct MsvcStringView {
    union {
        char inline_buf[16];
        const char* heap_ptr;
    } storage;
    std::size_t size;
    std::size_t cap;
};
static_assert(sizeof(MsvcStringView) == 32u);

struct Counters {
    std::uint64_t skipped = 0;
    std::uint64_t lazy_fallbacks = 0;
    std::uint64_t table_full = 0;
    std::uint64_t timeouts = 0;
};

enum class SlotState : std::uint32_t {
    Empty = 0u,
    Deferred = 1u,
    Loading = 2u,
    Done = 3u,
};

enum class InsertResult : std::uint8_t {
    InsertedDeferred = 0u,
    AlreadyPresent = 1u,
    TableFull = 2u,
};

enum class EnsureResult : std::uint8_t {
    Untracked = 0u,
    AlreadyLoaded = 1u,
    LoadedNow = 2u,
    Waited = 3u,
    Reentrant = 4u,
    Timeout = 5u,
};

inline bool ascii_eq_ci(const char* a, const char* b) noexcept {
    if (!a || !b) return false;
    while (*a != '\0' && *b != '\0') {
        unsigned char ca = static_cast<unsigned char>(*a++);
        unsigned char cb = static_cast<unsigned char>(*b++);
        if (ca >= 'A' && ca <= 'Z') ca = static_cast<unsigned char>(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = static_cast<unsigned char>(cb - 'A' + 'a');
        if (ca != cb) return false;
    }
    return *a == '\0' && *b == '\0';
}

// Opt in until reentrant constructors and timeouts are verified in-game.
inline bool parse_enabled_env(const char* value) noexcept {
    return ascii_eq_ci(value, "1") || ascii_eq_ci(value, "on") || ascii_eq_ci(value, "true");
}

inline bool read_msvc_string(const MsvcStringView& s, char* out, std::size_t out_cap) noexcept {
    if (!out || out_cap == 0u) return false;
    out[0] = '\0';
    if (s.size > s.cap || s.cap > kMaxMsvcStringCap || s.size >= out_cap) return false;
    const char* src = (s.cap > 15u) ? s.storage.heap_ptr : s.storage.inline_buf;
    if (s.size > 0u) {
        if (!src || std::memchr(src, '\0', s.size) != nullptr) return false;
        std::memcpy(out, src, s.size);
    }
    out[s.size] = '\0';
    return true;
}

// Normalizes separators ('\' -> '/'), ASCII lowercase, collapses "//", strips leading "./".
inline bool normalize_mesh_path(const char* in, char* out, std::size_t out_cap) noexcept {
    if (!in || !out || out_cap < 2u) return false;
    while (in[0] == '.' && (in[1] == '/' || in[1] == '\\')) in += 2;
    std::size_t n = 0u;
    for (std::size_t i = 0u; in[i] != '\0'; ++i) {
        unsigned char ch = static_cast<unsigned char>(in[i]);
        if (ch < 0x20u || ch == 0x7fu) return false;
        if (ch == '\\') ch = '/';
        else if (ch >= 'A' && ch <= 'Z') ch = static_cast<unsigned char>(ch - 'A' + 'a');
        if (ch == '/' && n > 0u && out[n - 1u] == '/') continue;
        if (n + 1u >= out_cap) return false;
        out[n++] = static_cast<char>(ch);
    }
    out[n] = '\0';
    return true;
}

inline bool has_parent_segment(const char* path) noexcept {
    if (!path) return true;
    const char* p = path;
    while (*p != '\0') {
        const char* seg = p;
        while (*p != '\0' && *p != '/') ++p;
        const std::size_t len = static_cast<std::size_t>(p - seg);
        if (len == 2u && seg[0] == '.' && seg[1] == '.') return true;
        if (*p == '/') ++p;
    }
    return false;
}

// Pure admission filter: skips only unloaded pdxmesh types strictly under gfx/models/debug/*.mesh,
// keeping NULL_MESH ("test_object_mesh") eager and leaving all textures (e.g. no_normal.dds) untouched.
inline bool should_skip_debug_mesh(std::uint32_t type_id, std::int32_t loaded_count,
                                   const char* name, const char* path) noexcept {
    if (type_id != kPdxMeshTypeId || loaded_count != 0 || !path || path[0] == '\0') {
        return false;
    }
    if (name && ascii_eq_ci(name, "test_object_mesh")) {
        return false;
    }
    char norm[kMaxStringLen]{};
    if (!normalize_mesh_path(path, norm, sizeof(norm)) || has_parent_segment(norm)) {
        return false;
    }
    static constexpr char kPrefix[] = "gfx/models/debug/";
    constexpr std::size_t kPrefixLen = sizeof(kPrefix) - 1u;
    static constexpr char kSuffix[] = ".mesh";
    constexpr std::size_t kSuffixLen = sizeof(kSuffix) - 1u;
    const std::size_t len = std::strlen(norm);
    if (len <= kPrefixLen + kSuffixLen) return false;
    if (std::memcmp(norm, kPrefix, kPrefixLen) != 0) return false;
    if (std::memcmp(norm + len - kSuffixLen, kSuffix, kSuffixLen) != 0) return false;
    return true;
}

inline std::size_t hash_key(std::uintptr_t key) noexcept {
    std::uint64_t x = static_cast<std::uint64_t>(key);
    x ^= x >> 33;
    x *= 0xff51afd7ed558ccdULL;
    x ^= x >> 33;
    return static_cast<std::size_t>(x) & (kTableCap - 1u);
}

// Static POD lock-free open-addressed table (zero heap, zero emutls, zero atexit).
struct DeferredTable {
    struct Slot {
        std::atomic<std::uintptr_t> key{0u};
        std::atomic<std::uint32_t> state{static_cast<std::uint32_t>(SlotState::Empty)};
        std::atomic<std::uint32_t> owner_tid{0u};
    };

    std::atomic<std::uint32_t> count{0u};
    Slot slots[kTableCap]{};

    constexpr DeferredTable() noexcept = default;

    void reset() noexcept {
        count.store(0u, std::memory_order_relaxed);
        for (std::size_t i = 0u; i < kTableCap; ++i) {
            slots[i].key.store(0u, std::memory_order_relaxed);
            slots[i].state.store(static_cast<std::uint32_t>(SlotState::Empty),
                                 std::memory_order_relaxed);
            slots[i].owner_tid.store(0u, std::memory_order_relaxed);
        }
    }

    Slot* find(std::uintptr_t key) noexcept {
        if (key == 0u) return nullptr;
        const std::size_t base = hash_key(key);
        for (std::size_t i = 0u; i < kTableCap; ++i) {
            Slot& s = slots[(base + i) & (kTableCap - 1u)];
            const std::uintptr_t k = s.key.load(std::memory_order_acquire);
            if (k == key) return &s;
            if (k == 0u) return nullptr;
        }
        return nullptr;
    }

    InsertResult try_insert_deferred(std::uintptr_t key, Slot** out_slot = nullptr) noexcept {
        if (out_slot) *out_slot = nullptr;
        if (key == 0u) return InsertResult::TableFull;
        const std::size_t base = hash_key(key);
        for (std::size_t i = 0u; i < kTableCap; ++i) {
            Slot& s = slots[(base + i) & (kTableCap - 1u)];
            std::uintptr_t k = s.key.load(std::memory_order_acquire);
            if (k == key) {
                if (out_slot) *out_slot = &s;
                return InsertResult::AlreadyPresent;
            }
            if (k == 0u) {
                if (count.load(std::memory_order_relaxed) >= kTableMaxLoad) {
                    return InsertResult::TableFull;
                }
                std::uintptr_t expected = 0u;
                if (s.key.compare_exchange_strong(expected, key,
                                                    std::memory_order_acq_rel,
                                                    std::memory_order_acquire)) {
                    s.owner_tid.store(0u, std::memory_order_relaxed);
                    s.state.store(static_cast<std::uint32_t>(SlotState::Deferred),
                                  std::memory_order_release);
                    count.fetch_add(1u, std::memory_order_relaxed);
                    if (out_slot) *out_slot = &s;
                    return InsertResult::InsertedDeferred;
                }
                if (expected == key) {
                    if (out_slot) *out_slot = &s;
                    return InsertResult::AlreadyPresent;
                }
            }
        }
        return InsertResult::TableFull;
    }

    template <typename LoadFn, typename NowMsFn, typename YieldFn>
    EnsureResult ensure_loaded(std::uintptr_t key, std::uint32_t tid, std::uint32_t timeout_ms,
                               LoadFn&& load_fn, NowMsFn&& now_ms_fn, YieldFn&& yield_fn) noexcept(noexcept(load_fn())) {
        Slot* s = find(key);
        if (!s) return EnsureResult::Untracked;

        bool waited = false;
        std::uint64_t wait_start_ms = 0u;
        for (std::uint32_t spin = 0u;; ++spin) {
            const auto st = static_cast<SlotState>(s->state.load(std::memory_order_acquire));
            if (st == SlotState::Done) {
                return waited ? EnsureResult::Waited : EnsureResult::AlreadyLoaded;
            }
            if (st == SlotState::Empty) {
                // Slot key is published just before state becomes Deferred; spin briefly.
                yield_fn(spin);
                continue;
            }
            if (st == SlotState::Deferred) {
                std::uint32_t expected = static_cast<std::uint32_t>(SlotState::Deferred);
                if (s->state.compare_exchange_strong(
                        expected, static_cast<std::uint32_t>(SlotState::Loading),
                        std::memory_order_acq_rel, std::memory_order_acquire)) {
                    struct Guard {
                        Slot* slot;
                        SlotState next = SlotState::Deferred;
                        ~Guard() noexcept {
                            slot->owner_tid.store(0u, std::memory_order_relaxed);
                            slot->state.store(static_cast<std::uint32_t>(next),
                                              std::memory_order_release);
                        }
                    } guard{s};
                    s->owner_tid.store(tid, std::memory_order_release);
                    load_fn();
                    guard.next = SlotState::Done;
                    return EnsureResult::LoadedNow;
                }
                continue;
            }
            // Loading: avoid self-deadlock on re-entrant requests from the loading thread.
            if (s->owner_tid.load(std::memory_order_acquire) == tid) {
                return EnsureResult::Reentrant;
            }
            const std::uint64_t now = now_ms_fn();
            if (!waited) {
                waited = true;
                wait_start_ms = now;
            } else if (now >= wait_start_ms && (now - wait_start_ms) >= timeout_ms) {
                return EnsureResult::Timeout;
            }
            yield_fn(spin);
        }
    }
};

// Runtime hook lifecycle (implemented in debug_mesh_skip.cpp).
bool prepare(unsigned char* base, bool enabled = true) noexcept;
Counters stats() noexcept;
std::size_t format_summary(char* buf, std::size_t cap) noexcept;

}  // namespace v3::debug_mesh_skip
