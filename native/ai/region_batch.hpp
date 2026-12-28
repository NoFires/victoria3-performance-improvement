#pragma once

#include <cstdint>

namespace v3::action_batch::region {
constexpr unsigned capacity=1024;
constexpr unsigned width=64;
constexpr unsigned levels=8;
using Bits=std::uint64_t;

// The pool's sparse handle range can exceed the number of live countries.
constexpr unsigned pool_limit=4096;
constexpr unsigned no_row=capacity;

// A mutation marker requests a comparison only if the masks are used again.
// A changed, marked snapshot expires for this pass. An unmarked change
// could have affected earlier decisions and must fail the exit audit.
enum class Check { unchanged, expired, failed };

struct SnapshotState {
    bool dirty{}, invalid{};

    template<class Gather, class Same>
    Check before_reuse(Gather gather, Same same) noexcept {
        if (invalid) return Check::expired;
        if (!dirty) return Check::unchanged;
        if (!gather()) {
            invalid=true;
            return Check::failed;
        }
        if (!same()) {
            invalid=true;
            return Check::expired;
        }
        dirty=false;
        return Check::unchanged;
    }

    template<class Audit>
    bool exit_ok(Audit audit) const noexcept {
        return invalid || dirty || audit();
    }
};

// Rebuilt once per snapshot. Index zero is a valid region, not an empty slot.
struct RegionIndex {
    struct Entry { std::uintptr_t key{}; unsigned row{}; };
    static constexpr unsigned slots=2*width;
    Entry table[slots]{};

    static constexpr unsigned first(std::uintptr_t key) noexcept {
        const auto value=static_cast<std::uint32_t>((key>>4) ^ (key>>21));
        return (value * 2654435769u) >> 25;
    }
    bool insert(std::uintptr_t key, unsigned row) noexcept {
        if (!key || row>=width) return false;
        for (unsigned i=0,j=first(key);i<slots;++i,j=(j+1)%slots) {
            if (table[j].key==key) return false;
            if (!table[j].key) { table[j]={key,row}; return true; }
        }
        return false;
    }
    unsigned find(std::uintptr_t key) const noexcept {
        for (unsigned i=0,j=first(key);i<slots;++i,j=(j+1)%slots) {
            if (!table[j].key) break;
            if (table[j].key==key) return table[j].row;
        }
        return width;
    }
};

struct Input {
    Bits local[capacity]{};
    unsigned char rank[capacity]{};
    // Only a confirmed subject may be removed. Unknowns remain candidates.
    unsigned char subject[capacity]{};
};

struct Output {
    Bits lower[levels]{};
    Bits independent[levels]{};
};
static_assert(sizeof(Output)==128);

// The exclusive prefix for a rank contains all regions occupied by at
// least one country of strictly lower rank. Keep a separate superset for
// objectives whose scripts explicitly require a non-subject country.
inline bool reduce(const Input& in, Output& out, unsigned n) noexcept {
    if (!n || n>capacity) return false;
    Output groups{};
    for (unsigned i=0;i<n;++i) {
        const unsigned rank=in.rank[i];
        if (rank>=levels) return false;
        groups.lower[rank] |= in.local[i];
        if (in.subject[i]!=1) groups.independent[rank] |= in.local[i];
    }
    out={};
    for (unsigned i=1;i<levels;++i) {
        out.lower[i]=out.lower[i-1] | groups.lower[i-1];
        out.independent[i]=out.independent[i-1] | groups.independent[i-1];
    }
    return true;
}

enum class Decision : unsigned char { native, no_claim, no_lower, subjects_only };

// Only use with validated stock objective scripts. In particular friendship
// has no non-subject requirement. Never turn a surviving entry into success.
constexpr Decision decide(unsigned type, int claims, unsigned index, unsigned rank,
                          const Output& table) noexcept {
    if (type==1 && !claims) return Decision::no_claim;
    if (type<2 || type>4 || index>=width || rank>=levels) return Decision::native;
    const auto bit=Bits{1}<<index;
    if (!(table.lower[rank]&bit)) return Decision::no_lower;
    if (type!=3 && !(table.independent[rank]&bit)) return Decision::subjects_only;
    return Decision::native;
}
} // namespace v3::action_batch::region
