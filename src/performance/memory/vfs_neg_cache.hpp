#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace v3::vfs_neg_cache {

// Victoria 3 1.15.3 RVAs (base 0x140000000), independently verified on disk.
constexpr std::uintptr_t kRvaDirArchiver = 0x46a5fd0u;
constexpr std::uintptr_t kRvaDirDescStr = 0x4b2f840u;
constexpr std::uintptr_t kRvaDirOpenArchive = 0x3e2a5f0u;
constexpr std::uintptr_t kRvaDirOpenReadThunk = 0x3e2a940u;
constexpr std::uintptr_t kRvaDirOpenReadImpl = 0x3e2a810u;
constexpr std::uintptr_t kRvaDirStat = 0x3e2ab80u;
constexpr std::uintptr_t kRvaPlatformStat = 0x3e2a250u;
constexpr std::uintptr_t kRvaTlsErrSiteA = 0x3e2a639u;
constexpr std::uintptr_t kRvaTlsErrSiteB = 0x3e2a3aau;
constexpr std::uintptr_t kRvaTlsErrSiteC = 0x3e2a8eau;

// PhysFS TLS error code slot shifted from 0x5918 (1.15.1) to 0x5928 (1.15.3).
constexpr std::size_t kTlsErrOffset = 0x5928u;
constexpr std::int32_t kPhysfsErrNotFound = 0x0b;

constexpr std::size_t kMaxRelPath = 512u;
constexpr std::size_t kMaxRootPath = 512u;
constexpr std::size_t kMaxRoots = 128u;
constexpr std::size_t kPtrHintSlots = 256u;
constexpr std::uint64_t kCanaryInterval = 64ULL;

constexpr std::uint64_t kFnvOffset = 14695981039346656037ULL;
constexpr std::uint64_t kFnvPrime = 1099511628211ULL;

enum class Mode : std::uint8_t {
    off = 0,
    measure = 1,
    on = 2,
};

enum class RootClass : std::uint8_t {
    other = 0,
    game = 1,
    dlc = 2,
};

inline bool ascii_ieq_n(const char* a, const char* b, std::size_t n) noexcept {
    for (std::size_t i = 0; i < n; ++i) {
        unsigned char ca = static_cast<unsigned char>(a[i]);
        unsigned char cb = static_cast<unsigned char>(b[i]);
        if (ca >= 'A' && ca <= 'Z') ca = static_cast<unsigned char>(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = static_cast<unsigned char>(cb - 'A' + 'a');
        if (ca != cb) return false;
    }
    return true;
}

inline bool ascii_ieq(const char* a, const char* b) noexcept {
    std::size_t i = 0;
    while (a[i] != '\0' && b[i] != '\0') {
        unsigned char ca = static_cast<unsigned char>(a[i]);
        unsigned char cb = static_cast<unsigned char>(b[i]);
        if (ca >= 'A' && ca <= 'Z') ca = static_cast<unsigned char>(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = static_cast<unsigned char>(cb - 'A' + 'a');
        if (ca != cb) return false;
        ++i;
    }
    return a[i] == '\0' && b[i] == '\0';
}

inline bool is_dos_device_stem(const char* comp, std::size_t len) noexcept {
    std::size_t stem = 0;
    while (stem < len && comp[stem] != '.') ++stem;
    if (stem == 3u) {
        return ascii_ieq_n(comp, "con", 3u) ||
               ascii_ieq_n(comp, "prn", 3u) ||
               ascii_ieq_n(comp, "aux", 3u) ||
               ascii_ieq_n(comp, "nul", 3u);
    }
    if (stem == 4u) {
        if (ascii_ieq_n(comp, "com", 3u) || ascii_ieq_n(comp, "lpt", 3u)) {
            const char d = comp[3];
            return d >= '1' && d <= '9';
        }
    }
    return false;
}

inline std::uint64_t fnv1a_lower_bytes(const char* s, std::size_t n) noexcept {
    std::uint64_t h = kFnvOffset;
    for (std::size_t i = 0; i < n; ++i) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        if (c >= 'A' && c <= 'Z') c = static_cast<unsigned char>(c - 'A' + 'a');
        h ^= static_cast<std::uint64_t>(c);
        h *= kFnvPrime;
    }
    return h | 1ULL;
}

// Single-pass PhysFS relative path validator + ASCII-lowercase FNV-1a-64 (| 1).
// Returns key length (>= 1) on success, or -1 if the path must ALWAYS fall back
// to native OS queries (zero false-negative contract for Windows filesystem rules).
inline int normalize_and_hash(const char* name, std::uint64_t& out_hash) noexcept {
    if (!name || name[0] == '\0' || name[0] == '/') return -1;

    std::uint64_t h = kFnvOffset;
    std::size_t len = 0;
    std::size_t comp_start = 0;
    std::size_t comp_len = 0;
    unsigned char last_in_comp = 0;

    auto finish_component = [&]() noexcept -> bool {
        if (comp_len == 0u) return false;
        if (last_in_comp == '.' || last_in_comp == ' ') return false;
        if (comp_len == 1u && name[comp_start] == '.') return false;
        if (comp_len == 2u && name[comp_start] == '.' && name[comp_start + 1u] == '.') return false;
        if (is_dos_device_stem(name + comp_start, comp_len)) return false;
        return true;
    };

    for (;; ++len) {
        const unsigned char raw = static_cast<unsigned char>(name[len]);
        if (raw == '\0') {
            if (!finish_component()) return -1;
            out_hash = h | 1ULL;
            return static_cast<int>(len);
        }
        if (len + 1u >= kMaxRelPath) return -1;
        if (raw < 0x20u || raw >= 0x80u) return -1;
        if (raw == '\\' || raw == ':' || raw == '*' || raw == '?' ||
            raw == '"' || raw == '<' || raw == '>' || raw == '|' || raw == '~') {
            return -1;
        }
        if (raw == '/') {
            if (!finish_component()) return -1;
            comp_start = len + 1u;
            comp_len = 0u;
            last_in_comp = 0u;
            h ^= static_cast<std::uint64_t>('/');
            h *= kFnvPrime;
            continue;
        }
        unsigned char c = raw;
        if (c >= 'A' && c <= 'Z') c = static_cast<unsigned char>(c - 'A' + 'a');
        h ^= static_cast<std::uint64_t>(c);
        h *= kFnvPrime;
        ++comp_len;
        last_in_comp = raw;
    }
}

// Normalizes a root path into lowercase ASCII with '/' separators and no trailing '/'.
// Returns false on non-ASCII, control chars, traversal, or overflow.
inline bool normalize_root_path(const char* raw, char* out, std::size_t cap) noexcept {
    if (!raw || !out || cap < 4u) return false;
    std::size_t n = 0;
    for (std::size_t i = 0; raw[i] != '\0'; ++i) {
        unsigned char c = static_cast<unsigned char>(raw[i]);
        if (c < 0x20u || c >= 0x80u) return false;
        if (c == '\\') c = '/';
        else if (c >= 'A' && c <= 'Z') c = static_cast<unsigned char>(c - 'A' + 'a');
        if (c == '/' && n > 0u && out[n - 1u] == '/') continue;
        if (n + 1u >= cap) return false;
        out[n++] = static_cast<char>(c);
    }
    while (n > 0u && out[n - 1u] == '/') --n;
    if (n == 0u) return false;
    out[n] = '\0';
    // Reject parent/self traversal segments in roots.
    std::size_t pos = 0;
    while (pos < n) {
        std::size_t end = pos;
        while (end < n && out[end] != '/') ++end;
        const std::size_t slen = end - pos;
        if ((slen == 1u && out[pos] == '.') ||
            (slen == 2u && out[pos] == '.' && out[pos + 1u] == '.')) {
            return false;
        }
        pos = end + 1u;
    }
    return true;
}

inline bool is_single_segment(const char* s) noexcept {
    return s && s[0] != '\0' && std::strchr(s, '/') == nullptr;
}

// Strict immutable-root allowlist:
// - <game>/{game,jomini,clausewitz,platform_specific_game_data}
// - <game>/game/dlc/<single_dir>
// Workshop items, local mods and user data can change without a remount.
inline RootClass classify_normalized_root(const char* root_norm, const char* game_norm) noexcept {
    if (!root_norm || root_norm[0] == '\0') return RootClass::other;
    if (game_norm && game_norm[0] != '\0') {
        const std::size_t glen = std::strlen(game_norm);
        if (std::strncmp(root_norm, game_norm, glen) == 0 && root_norm[glen] == '/') {
            const char* tail = root_norm + glen + 1u;
            if (std::strcmp(tail, "game") == 0 ||
                std::strcmp(tail, "jomini") == 0 ||
                std::strcmp(tail, "clausewitz") == 0 ||
                std::strcmp(tail, "platform_specific_game_data") == 0) {
                return RootClass::game;
            }
            constexpr char kDlcPrefix[] = "game/dlc/";
            constexpr std::size_t kDlcLen = sizeof(kDlcPrefix) - 1u;
            if (std::strncmp(tail, kDlcPrefix, kDlcLen) == 0 &&
                is_single_segment(tail + kDlcLen)) {
                return RootClass::dlc;
            }
        }
    }
    return RootClass::other;
}

// Hints and concurrent probes borrow immutable roots. Retire their predictions
// without freeing their storage or re-indexing user content in an I/O callback.
inline std::atomic<std::uint64_t> g_cache_epoch{};

inline void invalidate_vfs_neg_cache() noexcept {
    g_cache_epoch.fetch_add(1, std::memory_order_release);
}

// Compact sorted, deduplicated u64 FNV-1a (| 1) array (8 bytes/key, zero hash slack).
// Collisions can only report "maybe present" -> native OS check (ZERO false negatives).
class RootHashSet {
public:
    RootHashSet() noexcept = default;
    ~RootHashSet() noexcept { release(); }

    RootHashSet(const RootHashSet&) = delete;
    RootHashSet& operator=(const RootHashSet&) = delete;

    bool current() const noexcept {
        return epoch_ == g_cache_epoch.load(std::memory_order_acquire);
    }

    void release() noexcept {
        std::free(hashes_);
        hashes_ = nullptr;
        count_ = 0u;
        cap_ = 0u;
    }

    bool push(std::uint64_t h) noexcept {
        if (count_ == cap_) {
            const std::size_t next = (cap_ == 0u) ? 64u : (cap_ * 2u);
            if (next < cap_ || next > (std::size_t{1} << 24)) return false;
            auto* const np = static_cast<std::uint64_t*>(
                std::realloc(hashes_, next * sizeof(std::uint64_t)));
            if (!np) return false;
            hashes_ = np;
            cap_ = next;
        }
        hashes_[count_++] = h;
        return true;
    }

    bool finalize() noexcept {
        if (count_ == 0u) {
            release();
            return true;
        }
        std::sort(hashes_, hashes_ + count_);
        const std::size_t unique_n = static_cast<std::size_t>(
            std::unique(hashes_, hashes_ + count_) - hashes_);
        count_ = unique_n;
        auto* const shrunk = static_cast<std::uint64_t*>(
            std::realloc(hashes_, count_ * sizeof(std::uint64_t)));
        if (shrunk) {
            hashes_ = shrunk;
            cap_ = count_;
        }
        return true;
    }

    bool contains(std::uint64_t target) const noexcept {
        if (count_ == 0u) return false;
        std::size_t lo = 0u;
        std::size_t hi = count_ - 1u;
        while (lo <= hi) {
            const std::uint64_t vlo = hashes_[lo];
            const std::uint64_t vhi = hashes_[hi];
            if (target < vlo || target > vhi) return false;
            if (vlo == vhi) return target == vlo;
            std::size_t mid = lo + ((hi - lo) >> 1u);
            if (hi - lo > 16u) {
                __extension__ using u128 = unsigned __int128;
                const u128 span = static_cast<u128>(vhi - vlo);
                const u128 off = static_cast<u128>(target - vlo);
                mid = lo + static_cast<std::size_t>((off * static_cast<u128>(hi - lo)) / span);
            }
            const std::uint64_t vmid = hashes_[mid];
            if (vmid == target) return true;
            if (vmid < target) lo = mid + 1u;
            else {
                if (mid == 0u) return false;
                hi = mid - 1u;
            }
        }
        return false;
    }

    std::size_t size() const noexcept { return count_; }

private:
    const std::uint64_t epoch_ = g_cache_epoch.load(std::memory_order_acquire);
    std::uint64_t* hashes_ = nullptr;
    std::size_t count_ = 0u;
    std::size_t cap_ = 0u;
};

// Canary sampling / permanent-trip controller (lock-free, 0 heap alloc).
struct CanaryGate {
    std::atomic<std::uint64_t> skipped_total{0};
    std::atomic<std::uint64_t> checked_total{0};
    std::atomic<std::uint64_t> mismatches{0};
    std::atomic<std::uint8_t> tripped{0};

    void reset() noexcept {
        skipped_total.store(0u, std::memory_order_relaxed);
        checked_total.store(0u, std::memory_order_relaxed);
        mismatches.store(0u, std::memory_order_relaxed);
        tripped.store(0u, std::memory_order_relaxed);
    }

    bool is_tripped() const noexcept {
        return tripped.load(std::memory_order_acquire) != 0u;
    }

    // Returns true if this predicted miss must be verified against the real OS call.
    bool should_verify(std::uint64_t interval = kCanaryInterval) noexcept {
        const std::uint64_t seq = skipped_total.fetch_add(1u, std::memory_order_relaxed) + 1u;
        return interval != 0u && (seq % interval) == 0u;
    }

    // Records real OS result for a canary probe. Any false negative trips permanently.
    void record_verify(bool actually_exists) noexcept {
        checked_total.fetch_add(1u, std::memory_order_relaxed);
        if (actually_exists) {
            mismatches.fetch_add(1u, std::memory_order_relaxed);
            tripped.store(1u, std::memory_order_release);
        }
    }
};

// Pure pointer-reuse-safe entry identity check (never trusts raw opaque pointer alone).
inline bool opaque_matches(const char* stored_opaque, const char* live_opaque) noexcept {
    return stored_opaque && live_opaque && std::strcmp(stored_opaque, live_opaque) == 0;
}

inline bool parse_enabled_env(const char* value) noexcept {
    return !(value != nullptr && value[0] == '0' && value[1] == '\0');
}

// Native stat/open overwrite stale errors at 0x3e2a3bc and 0x3e238a6.
inline bool set_err_not_found(std::int32_t* err) noexcept {
    if (!err) return false;
    *err = kPhysfsErrNotFound;
    return true;
}

inline Mode parse_mode_env(const char* value) noexcept {
    if (!value || value[0] == '\0') return Mode::on; // Promoted default: 0 FN + canary trip + kill switch.
    if (ascii_ieq(value, "off") || ascii_ieq(value, "0")) return Mode::off;
    if (ascii_ieq(value, "measure")) return Mode::measure;
    if (ascii_ieq(value, "on")) return Mode::on;
    return Mode::on;
}

inline const char* mode_name(Mode m) noexcept {
    switch (m) {
    case Mode::off: return "off";
    case Mode::measure: return "measure";
    case Mode::on: return "on";
    }
    return "off";
}

inline std::size_t format_summary(char* buf, std::size_t cap,
                                  Mode mode, unsigned tripped,
                                  unsigned roots_indexed, unsigned roots_skipped,
                                  unsigned long long keys_total,
                                  unsigned long long probes,
                                  unsigned long long pred_misses,
                                  unsigned long long fast_skips,
                                  unsigned long long unsafe_paths,
                                  unsigned long long canary_checked,
                                  unsigned long long mismatches) noexcept {
    if (!buf || !cap) return 0;
    const int n = std::snprintf(
        buf, cap,
        "[vfs_neg_cache] mode=%s tripped=%u roots=%u skipped_roots=%u keys=%llu "
        "probes=%llu pred_misses=%llu fast_skips=%llu unsafe=%llu canary=%llu mismatches=%llu\n",
        mode_name(mode), tripped, roots_indexed, roots_skipped, keys_total,
        probes, pred_misses, fast_skips, unsafe_paths, canary_checked, mismatches);
    if (n < 0 || static_cast<std::size_t>(n) >= cap) {
        buf[0] = '\0';
        return 0;
    }
    return static_cast<std::size_t>(n);
}

bool prepare(unsigned char* base, bool enable) noexcept;
std::size_t summary(char* buf, std::size_t cap) noexcept;

} // namespace v3::vfs_neg_cache
