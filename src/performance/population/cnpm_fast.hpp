#pragma once

#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>
#include "../scheduling/mp_state.hpp"

namespace v3::cnpm_fast {

// Victoria 3 1.15.3 RVAs (base 0x140000000).
constexpr std::uintptr_t rva_cnpm_eval = 0xe5edd0;
constexpr std::uintptr_t rva_cnpm_site = 0xe5c315;
constexpr std::uintptr_t rva_cnpm_ret = 0xe5c324;
constexpr std::uintptr_t rva_cnpm_pop_iter = 0xe5f440;
constexpr std::uintptr_t rva_cnpm_loop_site = 0xe5ef91;
constexpr std::uintptr_t rva_cnpm_other_mov = 0xe60da0;
constexpr std::uintptr_t rva_cnpm_support = 0x1711a40;
constexpr std::uintptr_t rva_lookup_mov = 0x943a50;
constexpr std::uintptr_t rva_release_ctrl = 0x798ad0;
constexpr std::uintptr_t rva_lookup_cult = 0x989840;
constexpr std::uintptr_t rva_lookup_mov_id = 0x9c6d50;
constexpr std::uintptr_t rva_pop_can_pol = 0xe79e10;
constexpr std::uintptr_t rva_pop_size = 0xe78e00;
constexpr std::uintptr_t rva_pop_wealth = 0xe7a330;
constexpr std::uintptr_t rva_pop_pol_str = 0xea12a0;
constexpr std::uintptr_t rva_tls_ctx_init = 0x3e22520;
constexpr std::uintptr_t rva_tls_cb0 = 0x4415344;
constexpr std::uintptr_t rva_ctx_default_site = 0x3e22545;
constexpr std::uintptr_t rva_support_cap_site = 0xe5f6db;
constexpr std::uintptr_t rva_rt_get_size = 0x4417988;

constexpr std::uintptr_t rva_mp_flag = v3::mp_state::kRvaMpRole;
constexpr std::uintptr_t rva_db_init_flag = 0x54658c8;
constexpr std::uintptr_t rva_ctx_global = 0x5c70d70;
constexpr std::uintptr_t rva_mem_mgr = 0x5462450;
constexpr std::uintptr_t rva_tls_index = 0x5c3cc00;
constexpr std::uintptr_t rva_weight_pop = 0x5c447e8;      // 0xe5f0a5
constexpr std::uintptr_t rva_support_cap_mul = 0x5c44810; // 0xe5f6db
constexpr std::uintptr_t rva_weight_wealth = 0x5c44890;   // 0xe5f1f9
constexpr std::uintptr_t rva_weight_pol = 0x5c447b8;      // 0xe5f34d

// TLS offsets verified from 1.15.3 PE disassembly (0x4415350, 0x7d2800, 0x35bb480).
constexpr std::size_t tls_off_dyn_init = 0x44;
constexpr std::size_t tls_off_flag_596c = 0x596c;
constexpr std::size_t tls_off_prev_ctx = 0x6178;
constexpr std::size_t tls_off_flag_6190 = 0x6190;
constexpr std::size_t tls_off_ctx_bits = 0x86b0;
constexpr std::size_t tls_off_ctx_id = 0x86f8;

// Parallel dispatch thresholds (each pop evaluates 1..M script triggers/values ~3-10 us).
constexpr std::int32_t min_parallel_pops = 64;
constexpr std::size_t min_chunk_pops = 32;
constexpr unsigned max_workers = 8;

// Compare only like-sized batches. A probe consumes its evidence and never trains itself.
struct BatchFeedback {
    std::uint64_t session{};
    unsigned workers{}, slices{}, streak{};

    static constexpr unsigned bucket(std::size_t rows, std::size_t others) noexcept {
        const auto r = std::bit_width(rows / min_chunk_pops);
        const auto m = std::bit_width(others);
        return static_cast<unsigned>((r < 8 ? r : 7) * 8 + (m < 8 ? m : 7));
    }

    bool probe(std::uint64_t gen, unsigned w, unsigned base) noexcept {
        if (session != gen || workers != w || slices != base) *this = {gen, w, base, 0};
        if (streak < 3) return false;
        streak = 0;
        return true;
    }

    void observe(std::int64_t total, std::int64_t tail) noexcept {
        // The final participant runs alone for at least one eighth of the batch.
        streak = total > 0 && tail <= total && tail > (total - 1) / 8 ? streak + 1 : 0;
    }
};

template<class T>
inline T load_u(const void* p) noexcept {
    T v{};
    std::memcpy(&v, p, sizeof(v));
    return v;
}

template<class T>
inline void store_u(void* p, const T& v) noexcept {
    std::memcpy(p, &v, sizeof(v));
}

inline std::int64_t wrap_add_i64(std::int64_t a, std::int64_t b) noexcept {
    return static_cast<std::int64_t>(static_cast<std::uint64_t>(a) + static_cast<std::uint64_t>(b));
}

inline std::int64_t wrap_sub_i64(std::int64_t a, std::int64_t b) noexcept {
    return static_cast<std::int64_t>(static_cast<std::uint64_t>(a) - static_cast<std::uint64_t>(b));
}

inline std::int64_t wrap_mul_i64(std::int64_t a, std::int64_t b) noexcept {
    return static_cast<std::int64_t>(static_cast<std::uint64_t>(a) * static_cast<std::uint64_t>(b));
}

// Exact half-away-from-zero / 100000 rounding matching 0xe5f7ff..0xe5f8b4.
inline std::int64_t round_div_100000(std::int64_t v) noexcept {
    const std::int64_t adj = (v < 0) ? -50000LL : 50000LL;
    return wrap_add_i64(v, adj) / 100000LL;
}

// Exact UB-free replica of 0xe5f0ac..0xe5f129 fixed-point multiply (a * b) / 100000.
inline std::int64_t fixed_mul_exact(std::int64_t a, std::int64_t b) noexcept {
    constexpr std::uint64_t kBias = 0xb504f333ULL;
    constexpr std::uint64_t kLim = 0x16a09e666ULL;
    if (static_cast<std::uint64_t>(a) + kBias <= kLim &&
        static_cast<std::uint64_t>(b) + kBias <= kLim) {
        return wrap_mul_i64(a, b) / 100000LL;
    }
    const std::int64_t hi = (a < b) ? b : a;
    const std::int64_t lo = (a > b) ? b : a;
    const std::int64_t q = hi / 100000LL;
    const std::int64_t rem = wrap_sub_i64(hi, wrap_mul_i64(q, 100000LL));
    const std::int64_t p1 = wrap_mul_i64(rem, lo) / 100000LL;
    const std::int64_t p2 = wrap_mul_i64(lo, q);
    return wrap_add_i64(p1, p2);
}

// Exact UB-free replica of 0xe5f003..0xe5f0a5 / 0xe5f60e..0xe5f6d8 fixed-point divide.
inline std::int64_t fixed_div_exact(std::int64_t num, std::int64_t den) noexcept {
    if (den == 0) return 0xffffffffLL;
    constexpr std::uint64_t kBias = 0x53e2d6238da3ULL;
    constexpr std::uint64_t kLim = 0xa7c5ac471b46ULL;
    if (static_cast<std::uint64_t>(num) + kBias <= kLim) {
        return wrap_mul_i64(num, 100000LL) / den;
    }
    const std::int64_t abs_den =
        (den == std::numeric_limits<std::int64_t>::min()) ? den : (den < 0 ? -den : den);
    if (abs_den >= 0x2540be400LL) {
        const std::int64_t scaled_den = den / 100000LL;
        return num / scaled_den;
    }
    const std::int64_t q1 = num / 100000LL;
    const std::int64_t hi = wrap_mul_i64(q1, 100000LL);
    const std::int64_t lo = wrap_sub_i64(num, hi);
    const std::int64_t q2 = hi / den;
    const std::int64_t r2 = hi % den;
    const std::int64_t t1 = wrap_mul_i64(lo, 100000LL) / den;
    const std::int64_t t2 = wrap_mul_i64(r2, 100000LL) / den;
    const std::int64_t t3 = wrap_mul_i64(q2, 100000LL);
    return wrap_add_i64(wrap_add_i64(t1, t2), t3);
}

// 6 int64_t accumulators written by 0xe5f440 via [ctx+0x08,+0x10,+0x18,+0x48,+0x50,+0x58].
struct Accum6 {
    std::int64_t d_pop = 0;      // [ctx+0x08] -> rsp+0x38 (r8)
    std::int64_t d_wealth = 0;   // [ctx+0x10] -> rsp+0x40 (r10)
    std::int64_t d_pol = 0;      // [ctx+0x18] -> rsp+0x48 (r9)
    std::int64_t n_pop = 0;      // [ctx+0x48] -> rsp+0x58
    std::int64_t n_wealth = 0;   // [ctx+0x50] -> rbp-0x79
    std::int64_t n_pol = 0;      // [ctx+0x58] -> rbp-0x71

    void add(const Accum6& o) noexcept {
        d_pop = wrap_add_i64(d_pop, o.d_pop);
        d_wealth = wrap_add_i64(d_wealth, o.d_wealth);
        d_pol = wrap_add_i64(d_pol, o.d_pol);
        n_pop = wrap_add_i64(n_pop, o.n_pop);
        n_wealth = wrap_add_i64(n_wealth, o.n_wealth);
        n_pol = wrap_add_i64(n_pol, o.n_pol);
    }
};

// Mirrors the 0x60-byte context frame built at [rbp-0x41] inside 0xe5edd0.
struct PopIterCtx {
    void* f00_pred;       // [rbp-0x61]
    std::int64_t* f08_dp; // d_pop
    std::int64_t* f10_dw; // d_wealth
    std::int64_t* f18_dl; // d_pol
    void* f20_mov_type;   // r14
    std::int32_t* f28_id; // &rsp+0x30
    void** f30_ctrl;      // &rsp+0x50
    void* f38_mov;        // rbx
    void* f40_vec;        // r13+0x430
    std::int64_t* f48_np; // n_pop
    std::int64_t* f50_nw; // n_wealth
    std::int64_t* f58_nl; // n_pol
};
static_assert(sizeof(PopIterCtx) == 0x60 && offsetof(PopIterCtx, f48_np) == 0x48 &&
              offsetof(PopIterCtx, f58_nl) == 0x58);

// Pre-resolved existing political movement entry hoisted out of 0xe5f5b0..0xe5f5ef.
struct OtherMovSlot {
    void* type_def = nullptr;   // *(void**)(other_mov + 0x178)
    unsigned char* movement = nullptr; // base for +0x178 and +0x148
    std::int32_t id_190 = 0;    // *(int32_t*)(other_mov + 0x190)
    void* ctrl = nullptr;       // *(void**)(other_mov + 0x2f8), pinned once for whole call
};
static_assert(sizeof(OtherMovSlot) == 32);

// Snapshot of the 4 read-only game-context TLS fields read under 0xe5f440 (0x7d2800 & 0x35bb480).
// Note: TLS[0x44] is MSVC __dyn_tls_init (== 1 on every started thread via PE callback 0x4415344).
struct TlsContext {
    std::uint64_t ctx_id = 0;      // TLS[0x86f8] (active context index < 0x10)
    std::uint64_t prev_ctx = 0;    // TLS[0x6178]
    std::uint16_t f6190 = 0;       // TLS[0x6190..0x6191]
    std::uint8_t f596c = 0;        // TLS[0x596c]
};

// RAII guard binding caller's TlsContext onto a helper thread's TLS block and restoring on exit.
// Preserves bits 1..31 of TLS[0x86b0] in case lazy TLS init runs inside the chunk.
class TlsBindGuard {
public:
    TlsBindGuard(unsigned char* tls, const TlsContext& snap) noexcept : tls_(tls) {
        if (!tls_) return;
        old_86b0_bit0_ = load_u<std::uint32_t>(tls_ + tls_off_ctx_bits) & 1u;
        old_ctx_id_ = load_u<std::uint64_t>(tls_ + tls_off_ctx_id);
        old_prev_ctx_ = load_u<std::uint64_t>(tls_ + tls_off_prev_ctx);
        old_f6190_ = load_u<std::uint16_t>(tls_ + tls_off_flag_6190);
        old_f596c_ = tls_[tls_off_flag_596c];

        const std::uint32_t cur_bits = load_u<std::uint32_t>(tls_ + tls_off_ctx_bits);
        store_u<std::uint32_t>(tls_ + tls_off_ctx_bits, cur_bits | 1u);
        store_u<std::uint64_t>(tls_ + tls_off_ctx_id, snap.ctx_id);
        store_u<std::uint64_t>(tls_ + tls_off_prev_ctx, snap.prev_ctx);
        store_u<std::uint16_t>(tls_ + tls_off_flag_6190, snap.f6190);
        tls_[tls_off_flag_596c] = snap.f596c;
    }

    ~TlsBindGuard() noexcept {
        if (!tls_) return;
        store_u<std::uint64_t>(tls_ + tls_off_ctx_id, old_ctx_id_);
        store_u<std::uint64_t>(tls_ + tls_off_prev_ctx, old_prev_ctx_);
        store_u<std::uint16_t>(tls_ + tls_off_flag_6190, old_f6190_);
        tls_[tls_off_flag_596c] = old_f596c_;
        if (old_86b0_bit0_ == 0u) {
            const std::uint32_t cur_bits = load_u<std::uint32_t>(tls_ + tls_off_ctx_bits);
            store_u<std::uint32_t>(tls_ + tls_off_ctx_bits, cur_bits & ~1u);
        }
    }

    TlsBindGuard(const TlsBindGuard&) = delete;
    TlsBindGuard& operator=(const TlsBindGuard&) = delete;

private:
    unsigned char* tls_ = nullptr;
    std::uint32_t old_86b0_bit0_ = 0;
    std::uint64_t old_ctx_id_ = 0;
    std::uint64_t old_prev_ctx_ = 0;
    std::uint16_t old_f6190_ = 0;
    std::uint8_t old_f596c_ = 0;
};

// Exact replica of 0xe5f51a..0xe5f8b4 per-pop accumulation math.
inline void accumulate_pop_exact(Accum6& acc, bool can_pol, std::int64_t pop_sz,
                                 std::int64_t wealth, std::int64_t pol_str,
                                 std::int64_t sup_self, std::int64_t sup_other,
                                 std::int64_t support_cap_mul) noexcept {
    acc.d_pop = wrap_add_i64(acc.d_pop, pop_sz);
    acc.d_wealth = wrap_add_i64(acc.d_wealth, wealth);
    if (can_pol) {
        acc.d_pol = wrap_add_i64(acc.d_pol, pol_str);
    }
    if (pop_sz <= 0 || sup_self <= 0) return;
    const std::int64_t total_sup = wrap_add_i64(sup_other, sup_self);
    if (total_sup <= 0) return;

    const std::int64_t ratio = fixed_div_exact(sup_self, total_sup);
    const std::int64_t cap = fixed_mul_exact(sup_self, support_cap_mul);
    const std::int64_t share = (ratio < cap) ? ratio : cap;

    const std::int64_t scaled_pop = wrap_mul_i64(pop_sz, 100000LL);
    const std::int64_t n_pop_raw = fixed_mul_exact(share, scaled_pop);
    acc.n_pop = wrap_add_i64(acc.n_pop, round_div_100000(n_pop_raw));

    const std::int64_t n_wealth_raw = wrap_mul_i64(share, wealth);
    acc.n_wealth = wrap_add_i64(acc.n_wealth, round_div_100000(n_wealth_raw));

    if (can_pol) {
        const std::int64_t n_pol_raw = wrap_mul_i64(pol_str, share);
        acc.n_pol = wrap_add_i64(acc.n_pol, round_div_100000(n_pol_raw));
    }
}

struct FilterScratch {
    std::vector<void*> copied;
    std::vector<std::uint32_t> indices;
    void clear() noexcept {
        copied.clear();
        indices.clear();
    }
};

// One contiguous range, optionally followed by indices relative to that range.
// The input and indices stay live until every admitted helper has joined.
struct FilteredRows {
    void* const* pops = nullptr;
    std::size_t count = 0;
    const std::uint32_t* indices = nullptr;
    std::size_t prefix = 0;

    template<class Fn>
    void each(std::size_t begin, std::size_t end, Fn&& visit) const {
        const auto split = indices && prefix < end ? prefix : end;
        for (; begin < split; ++begin) visit(pops[begin]);
        for (; begin < end; ++begin) visit(pops[indices[begin - prefix]]);
    }
};

// Exact replica of 0xe5f454..0xe5f49c pop pre-filter when flag != 0, with 1-entry culture cache.
template<typename PopCultIdFn, typename CultMatchFn, typename PopRelPtrFn>
inline FilteredRows filter_pops_by_flag(
        void* const* pops, std::size_t n, bool p_cult, bool p_rel, const void* want_rel,
        PopCultIdFn&& pop_cult_id, CultMatchFn&& cult_matches, PopRelPtrFn&& pop_rel_ptr,
        FilterScratch& out, bool borrow) {
    out.clear();
    if (!pops || n == 0 || (!p_cult && !p_rel)) return {};
    bool have_last = false;
    std::int32_t last_cid = 0;
    bool last_match = false;
    auto matches = [&](void* pop) {
        if (p_cult) {
            const std::int32_t cid = pop_cult_id(pop);
            if (!have_last || cid != last_cid) {
                last_cid = cid;
                last_match = cult_matches(cid);
                have_last = true;
            }
            if (last_match) return true;
        }
        return p_rel && pop_rel_ptr(pop) == want_rel;
    };
    std::size_t i = 0;
    if (borrow && n <= UINT32_MAX) {
        while (i < n && !matches(pops[i])) ++i;
        if (i == n) return {};
        const auto first = i++;
        while (i < n && matches(pops[i])) ++i;
        const auto end = i;
        if (i < n) ++i;
        while (i < n && !matches(pops[i])) ++i;
        if (i == n) return {pops + first, end - first};
        // Only the tail needs storage. The native row count is a positive int32_t.
        auto& selected = out.indices;
        if (!selected.capacity()) selected.reserve(16);
        selected.push_back(static_cast<std::uint32_t>(i++ - first));
        for (; i < n; ++i)
            if (matches(pops[i])) selected.push_back(static_cast<std::uint32_t>(i - first));
        return {pops + first, end - first + selected.size(), selected.data(), end - first};
    }
    for (; i < n; ++i) {
        void* pop = pops[i];
        if (matches(pop)) out.copied.push_back(pop);
    }
    return {out.copied.data(), out.copied.size()};
}

inline std::int64_t compute_final_support(const Accum6& a, std::int64_t w_pop,
                                          std::int64_t w_wealth, std::int64_t w_pol) noexcept {
    std::int64_t out = 0;
    if (a.d_pop > 0) {
        out = wrap_add_i64(out, fixed_mul_exact(fixed_div_exact(a.n_pop, a.d_pop), w_pop));
    }
    if (a.d_wealth > 0) {
        out = wrap_add_i64(out, fixed_mul_exact(fixed_div_exact(a.n_wealth, a.d_wealth), w_wealth));
    }
    if (a.d_pol > 0) {
        out = wrap_add_i64(out, fixed_mul_exact(fixed_div_exact(a.n_pol, a.d_pol), w_pol));
    }
    return out;
}

inline unsigned choose_workers(std::size_t pop_count, unsigned hw_threads) noexcept {
    if (pop_count < static_cast<std::size_t>(min_parallel_pops) || hw_threads <= 1) return 1;
    unsigned w = hw_threads < max_workers ? hw_threads : max_workers;
    const std::size_t max_by_chunk = pop_count / min_chunk_pops;
    if (max_by_chunk < w) w = static_cast<unsigned>(max_by_chunk);
    return w < 1 ? 1 : w;
}

// Deterministic contiguous chunk map-reduce: exact integer addition order 0..W-1.
template<typename IterFn, typename DispatchFn>
inline Accum6 map_reduce_pops(void* const* pops, std::size_t n,
                              const PopIterCtx& template_ctx,
                              unsigned num_workers,
                              IterFn&& iter_fn,
                              DispatchFn&& dispatch_fn) {
    Accum6 total{};
    if (!pops || n == 0) return total;
    if (num_workers <= 1) {
        PopIterCtx ctx = template_ctx;
        ctx.f08_dp = &total.d_pop;
        ctx.f10_dw = &total.d_wealth;
        ctx.f18_dl = &total.d_pol;
        ctx.f48_np = &total.n_pop;
        ctx.f50_nw = &total.n_wealth;
        ctx.f58_nl = &total.n_pol;
        for (std::size_t i = 0; i < n; ++i) {
            iter_fn(&ctx, pops[i]);
        }
        return total;
    }

    Accum6 partials[max_workers]{};
    const unsigned w = num_workers > max_workers ? max_workers : num_workers;
    const std::size_t base_chunk = n / w;
    const std::size_t rem = n % w;

    dispatch_fn(w, [&](unsigned tid) {
        const std::size_t begin = tid * base_chunk + (tid < rem ? tid : rem);
        const std::size_t end = begin + base_chunk + (tid < rem ? 1u : 0u);
        Accum6& acc = partials[tid];
        PopIterCtx ctx = template_ctx;
        ctx.f08_dp = &acc.d_pop;
        ctx.f10_dw = &acc.d_wealth;
        ctx.f18_dl = &acc.d_pol;
        ctx.f48_np = &acc.n_pop;
        ctx.f50_nw = &acc.n_wealth;
        ctx.f58_nl = &acc.n_pol;
        for (std::size_t i = begin; i < end; ++i) {
            iter_fn(&ctx, pops[i]);
        }
    });

    for (unsigned tid = 0; tid < w; ++tid) {
        total.add(partials[tid]);
    }
    return total;
}

// Runtime hook lifecycle (implemented in cnpm_fast.cpp).
bool prepare(unsigned char* base, bool enabled);
// Writes: out[0]=calls_fast, out[1]=pops_fast.
void stats(unsigned long long* out);

} // namespace v3::cnpm_fast
