#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>

// 1.15.3, 0x0c86470 inside 0x0c86710. No game object or pointer into
// a temporary array survives the enclosing estimate.
namespace v3::eval_goods {
using Byte = unsigned char;

// Local research builds only. No new task bit, launch option or environment variable.
enum class Mode { off, check, fast };
inline constexpr Mode mode = Mode::off;

constexpr bool initialized(int epoch, int thread_epoch) noexcept {
    return epoch != 0 && epoch != -1 && epoch <= thread_epoch;
}

inline bool target(bool multiplayer, bool busy, uintptr_t caller, const void* out,
                   const Byte* args, const void* breakdown) noexcept {
    return !multiplayer && !busy && caller == 0x164de5b && out && args && !breakdown;
}

// An estimate owns the inline buffers until the game destroys the prepared
// table. The permit is consumed once, even if construction has to fall back.
struct Scope {
    bool busy{};
    const Byte* pending{};

    struct Guard {
        Scope& scope;
        const Byte* saved;
        bool was_busy;

        Guard(Scope& s, const Byte* args) noexcept : scope(s), saved(s.pending), was_busy(s.busy) {
            s.busy = true;
            s.pending = was_busy ? nullptr : args;
        }
        ~Guard() { scope.pending = saved; scope.busy = was_busy; }
        Guard(const Guard&) = delete;
        Guard& operator=(const Guard&) = delete;
    };

    bool claim(const Byte* args) noexcept {
        if (!pending || args != pending) return false;
        pending = nullptr;
        return true;
    }
};

template<class T>
inline T read(const void* p) noexcept {
    T value;
    std::memcpy(&value, p, sizeof(value));
    return value;
}

inline bool eligible(bool multiplayer, bool nested, uintptr_t site,
                     const void* out, const Byte* args) noexcept {
    return !multiplayer && !nested && site == 0xc8675b && out &&
           !(reinterpret_cast<uintptr_t>(out) & 15) && args &&
           read<const Byte*>(args) && read<const Byte*>(args + 8) &&
           read<const Byte*>(args + 0x10) &&
           (!args[0x40] || read<const Byte*>(args + 0x38));
}

inline bool no_merge(const Byte* args, const Byte* singleton, const Byte* table,
                     const Byte* predicate) noexcept {
    return args && singleton && table && predicate &&
           read<const Byte*>(args + 0x10) == singleton &&
           read<const Byte*>(singleton) == table && read<const Byte*>(table) == predicate;
}

// 0x149e160 enumerates two 64-bit masks. 0x14c9070 compares the amount
// as well as the goods pointer. Its third key (detail vector) is empty
// in both passes. Ascending canonical ID order agrees with 0x0abbef0.
struct GoodsList {
    const Byte* items[32];
    unsigned count{};

    bool build(const Byte* first, const Byte* second, const Byte* manager) noexcept {
        count = 0;
        if (!first || !second || !manager || read<uint32_t>(manager + 0xf08)) return false;
        for (auto* map : {first, second}) {
            const auto n = read<uint32_t>(map + 0x14);
            if (n > read<uint32_t>(map + 0x10) || (n && !read<const void*>(map + 8))) return false;
        }
        const auto* goods = read<const Byte*>(manager + 0x80);
        const auto size = read<int32_t>(manager + 0x8c);
        if (!goods || size <= 0) return false;
        for (unsigned word = 0; word < 2; ++word) {
            const unsigned offset = 0x20 + 8 * word;
            const auto a = read<uint64_t>(first + offset);
            const auto b = read<uint64_t>(second + offset);
            // The native scan advances one bit beyond its current item.
            // Leave the very last bit to the original constructor.
            if (word && ((a | b) >> 63)) return false;
            for (auto bits = a | b; bits; bits &= bits - 1) {
                const int id = int(word * 64) + std::countr_zero(bits);
                const auto bit = bits & -bits;
                const auto* order = (bit & a) ? first : second;
                if (count == 32 || id >= size || id >= read<int32_t>(order + 0x14) ||
                    !read<const void*>(order + 8)) return false;
                const auto* good = read<const Byte*>(goods + id * sizeof(void*));
                if (!good || read<int32_t>(good + 0x10) != id) return false;
                items[count++] = good;
                if (bit & a & b) {
                    const auto* other = read<const Byte*>(second + 8);
                    if (!other || id >= read<int32_t>(second + 0x14)) return false;
                    const auto* values = read<const Byte*>(first + 8);
                    if (read<uint64_t>(values + id * 8) != read<uint64_t>(other + id * 8)) {
                        if (count == 32) return false;
                        items[count++] = good;
                    }
                }
            }
        }
        return true;
    }
};

enum class Path { fallback, existing, supplied, direct, generated };

// Native hybrid allocators keep their data immediately after the vptr.
// 0x67efa0 releases only external storage. The original estimate destroys
// its result at 0xc8875d, before the caller's Scratch goes out of scope.
struct Vector {
    const void* data;
    uint32_t capacity, size;
    const void* allocator;
};
static_assert(sizeof(Vector) == 24);

template<unsigned N>
struct InlineBuffer {
    const Byte* table;
    Byte data[N * 8];
    const Byte* fallback;

    void assign(Byte* dest, const void* src, uint32_t n, const Byte* vt, const Byte* alloc) {
        Vector v{nullptr, n, n, alloc};
        if (n) {
            table = vt;
            fallback = alloc;
            std::memcpy(data, src, size_t(n) * 8);
            v.data = data;
            v.allocator = this;
        }
        std::memcpy(dest, &v, sizeof(v));
    }
    bool valid(const Vector& v, const Byte* vt, const Byte* alloc) const noexcept {
        if (!v.size) return !v.capacity && !v.data && v.allocator == alloc;
        return v.size == v.capacity && v.size <= N && v.data == data &&
               v.allocator == this && table == vt && fallback == alloc;
    }
};
static_assert(sizeof(InlineBuffer<128>) == 0x410 && sizeof(InlineBuffer<32>) == 0x110);

struct Scratch {
    const Byte *pool{}, *allocator{}, *amount_table{}, *list_table{};
    bool transferred{}, inlined{};
    InlineBuffer<128> amounts[2];
    InlineBuffer<32> goods;

    bool inline_orders(Byte* out, const Byte* left, const Byte* right, const GoodsList& list) {
        if (!pool || !allocator || !amount_table || !list_table || list.count > 32) return false;
        for (const auto* src : {left, right}) {
            const auto n = read<uint32_t>(src + 0x14);
            if (read<const Byte*>(src) != pool || n > 128 || (n && !read<const void*>(src + 8)) ||
                n > read<uint32_t>(src + 0x10) || read<uint32_t>(src + 0x3c)) return false;
        }
        // No changes to the caller's output until both maps qualify.
        for (unsigned i = 0; i < 2; ++i) {
            const auto* src = i ? right : left;
            auto* dst = out + i * 0x50;
            std::memcpy(dst, &pool, 8);
            amounts[i].assign(dst + 8, read<const void*>(src + 8), read<uint32_t>(src + 0x14),
                              amount_table, allocator);
            std::memcpy(dst + 0x20, src + 0x20, 16);
            const Vector empty{nullptr, 0, 0, allocator};
            std::memcpy(dst + 0x30, &empty, sizeof(empty));
            std::memcpy(dst + 0x48, src + 0x48, 4);
        }
        goods.assign(out + 0xa0, list.items, list.count, list_table, allocator);
        inlined = true;
        return true;
    }
};

inline bool compact(const Byte* map, const Byte* allocator) noexcept {
    for (unsigned offset : {8u, 0x30u}) {
        const auto v = read<Vector>(map + offset);
        if (v.capacity != v.size || !!v.data != !!v.size || !allocator || v.allocator != allocator) return false;
    }
    return true;
}

template<class Native>
void aggregate(Native& f, Byte* out, const uintptr_t* bounds, const Byte* manager, Scratch& s) {
    // 0xc947c0 preserves input order and processes detail records in 0x148b030.
    alignas(16) Byte left[0x50]{}, right[0x50]{};
    for (auto* map : {left, right}) {
        std::memcpy(map, &s.pool, 8);
        f.init(map + 8);
        f.init(map + 0x30);
    }
    for (auto p = bounds[0]; p != bounds[1]; p += 8) {
        const auto* entry = read<const Byte*>(reinterpret_cast<const void*>(p));
        f.merge(left, entry + 0x98);
        f.merge(right, entry + 0x48);
    }
    GoodsList list;
    if (!compact(left, s.allocator) || !compact(right, s.allocator) ||
        !list.build(left, right, manager)) {
        f.finish(out, left, right);
        return;
    }
    // Transfer both owned maps. Neither descriptor refers to stack data.
    std::memcpy(out, left, 0x4c);
    std::memcpy(out + 0x50, right, 0x4c);
    f.init(out + 0xa0);
    if (list.count) f.append(out + 0xa0, 0, list.items, int(list.count));
    s.transferred = true;
}

template<class Native>
inline Path construct(Native& f, Byte* out, const Byte* args, const Byte* manager,
                      Scratch& scratch) {
    const auto* state = read<const Byte*>(args);
    const auto* type = read<const Byte*>(args + 8);
    auto* building = f.building(state, type);
    if (f.exists(building)) {
        const auto begin = read<uintptr_t>(building + 0x1e8);
        const auto size = read<int32_t>(building + 0x1f4);
        const uintptr_t bounds[]{begin, begin + static_cast<uintptr_t>(size) * 8};
        if (scratch.pool && size >= 0 && size <= read<int32_t>(building + 0x1f0) &&
            (!size || (begin && !(begin & 7))) && bounds[1] >= begin)
            aggregate(f, out, bounds, manager, scratch);
        else f.range(out, bounds);
        return Path::existing;
    }
    if (!args[0x40]) {
        // The building query has already run. Do not repeat it on a miss.
        auto id = read<uint32_t>(state + 0xeb0);
        alignas(16) Byte generated[0x130], left[0x50], right[0x50];
        f.generated(generated, type, f.country(&id));
        f.copy(left, generated + 8);
        f.copy(right, generated + 0x58);
        f.finish(out, right, left);
        f.destroy_source(generated);
        return Path::generated;
    }
    // 0xc862b0 also clones a hash table and an auxiliary vector. Neither
    // is consumed here. Keep the same lifetime for the owner's reference.
    const auto* source = read<const Byte*>(args + 0x38);
    Byte* owner = read<Byte*>(source);
    if (owner) f.retain(owner);
    const auto* first = source + 8;
    const auto* second = source + 0x58;
    GoodsList list;
    const bool direct = list.build(first, second, manager);
    if (direct) {
        if (!scratch.inline_orders(out, second, first, list)) {
            f.copy(out + 0x50, first);
            f.copy(out, second);
            f.init(out + 0xa0);
            if (list.count) f.append(out + 0xa0, 0, list.items, int(list.count));
        }
    } else {
        // 0xc848e0 consumes both arguments, so it must receive owned copies.
        alignas(16) Byte left[0x50], right[0x50];
        f.copy(left, first);
        f.copy(right, second);
        f.finish(out, right, left);
    }
    f.release(&owner);
    return direct ? Path::direct : Path::supplied;
}

// Both results are live throughout this comparison. Reserve the whole trial
// buffer, including any trailing bytes beyond the native descriptor.
constexpr std::size_t result_size = 0xb8;
inline bool equivalent(const Byte* original, const Byte* trial, const Scratch* scratch = nullptr,
                       std::size_t trial_bytes = result_size) noexcept {
    if (!original || !trial || original == trial || trial_bytes < result_size) return false;
    constexpr unsigned offsets[]{8, 0x30, 0x58, 0x80, 0xa0};
    constexpr unsigned strides[]{8, 32, 8, 32, 8};
    constexpr unsigned limits[]{512, 128, 512, 128, 256};
    struct Span { uintptr_t lo, hi; } spans[10];
    unsigned used = 0;
    for (unsigned i = 0; i < 5; ++i) {
        const auto* a = original + offsets[i];
        const auto* b = trial + offsets[i];
        const auto cap = read<uint32_t>(a + 8);
        const auto n = read<uint32_t>(a + 12);
        if (n > limits[i] || n > cap || cap > INT32_MAX || !read<const void*>(a + 16) ||
            std::memcmp(a + 8, b + 8, 8)) return false;
        if (scratch && scratch->inlined) {
            if (read<const void*>(a + 16) != scratch->allocator) return false;
            const auto v = read<Vector>(b);
            if (i == 4) {
                if (!scratch->goods.valid(v, scratch->list_table, scratch->allocator)) return false;
            } else if (i % 2) {
                if (v.data || v.size || v.capacity || v.allocator != scratch->allocator) return false;
            } else if (!scratch->amounts[i / 2].valid(v, scratch->amount_table, scratch->allocator))
                return false;
        } else if (std::memcmp(a + 16, b + 16, 8)) return false;
        for (const auto* p : {a, b}) {
            const auto lo = read<uintptr_t>(p);
            if ((!lo && cap) || cap > (UINTPTR_MAX - lo) / strides[i]) return false;
            const auto hi = lo + uintptr_t(cap) * strides[i];
            auto overlaps = [&](const void* address, std::size_t bytes) {
                const auto begin = reinterpret_cast<uintptr_t>(address);
                // A zero-capacity pointer into the object is unsafe to free too.
                return lo >= begin ? lo - begin < bytes : hi > begin;
            };
            if (overlaps(original, result_size) || overlaps(trial, trial_bytes) ||
                (scratch && (p == a || !scratch->inlined) && overlaps(scratch, sizeof(*scratch))))
                return false;
            for (unsigned j = 0; j < used; ++j)
                if (lo && (lo == spans[j].lo || (lo < spans[j].hi && spans[j].lo < hi))) return false;
            spans[used++] = {lo, hi};
        }
        const auto* x = read<const Byte*>(a);
        const auto* y = read<const Byte*>(b);
        if (strides[i] == 32) {
            // 0x1489e94 initializes the 16-bit ID and three values, leaving bytes 2..7 unspecified.
            for (unsigned j = 0; j < n; ++j, x += 32, y += 32)
                if (read<uint16_t>(x) != read<uint16_t>(y) || std::memcmp(x + 8, y + 8, 24)) return false;
        } else if (n && std::memcmp(x, y, n * strides[i])) return false;
    }
    for (unsigned off : {0u, 0x50u}) {
        if (std::memcmp(original + off, trial + off, 8) ||
            std::memcmp(original + off + 0x20, trial + off + 0x20, 16) ||
            std::memcmp(original + off + 0x48, trial + off + 0x48, 4)) return false;
    }
    return true;
}

bool prepare(Byte* image);
std::size_t summary(char* buf, std::size_t capacity) noexcept;
} // namespace v3::eval_goods
