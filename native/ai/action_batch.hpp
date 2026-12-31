#pragma once

#include <atomic>
#include <bit>
#include <cstdint>
#include <limits>

// Offline reference model for the 1.15.3 action collector. No runtime hooks.
namespace v3::action_batch {
using Mask = std::uint64_t;
using Byte = unsigned char;
constexpr unsigned phases = 600;
constexpr unsigned limit = 64;
constexpr unsigned kinds = 59;
constexpr unsigned navy_a = 0x16, navy_b = 0x26;

// RVA 0x161a670: indexed jump table 0x161a9e4 -> 0x161a9b4.
// Only these four actions can change periods between calls.
constexpr Byte dispatch[kinds] = {
    0,1,2,0,2,1,3,3,2,3,2,4,3,2,2,2,
    0,0,0,0,2,0,5,4,2,6,7,8,2,4,0,9,
    9,0,8,4,9,2,10,11,8,8,8,2,2,8,0,2,
    8,8,2,4,8,2,2,9,4,8,0
};
constexpr Byte periods[] = {10,20,50,4,200,30,200,200,100,30,12,5};
constexpr Byte ordinary[kinds] = {
    10,20,50,10,50,20,4,4,50,4,50,200,4,50,50,50,
    10,10,10,10,50,10,30,200,50,200,200,100,50,200,10,30,
    30,10,100,200,30,50,12,5,100,100,100,50,50,100,10,50,
    100,100,50,200,100,50,50,30,200,100,10
};
constexpr Byte alternate(unsigned id) noexcept {
    switch (id) {
        case navy_a: case navy_b: return 1;
        case 0x19: return 4;
        case 0x1a: return 30;
        default: return ordinary[id];
    }
}
static_assert([] {
    for (unsigned j=0; j<kinds; ++j)
        if (ordinary[j]!=periods[dispatch[j]] || phases % ordinary[j] || phases % alternate(j)) return false;
    return true;
}());

struct Input {
    Byte period[limit]{}, other[limit]{};
};
struct Row { Mask normal{}, alternate{}; };
struct Table { Row rows[phases]{}; };
static_assert(sizeof(Input)==128 && sizeof(Table)==9600);

struct Layout {
    Input input{};
    unsigned count{};
    Mask navy{}, dynamic{};
    Byte ids[limit]{};

    bool append(unsigned id) noexcept {
        if (id>=kinds || count>=limit) return false;
        Mask bit = Mask{1} << count;
        if (id==navy_a || id==navy_b) navy |= bit;
        if (alternate(id)!=ordinary[id]) dynamic |= bit;
        input.period[count]=ordinary[id];
        input.other[count]=alternate(id);
        ids[count++]=static_cast<Byte>(id);
        return true;
    }
};

inline Row calculate(const Input& in, unsigned phase) noexcept {
    Row out;
    for (unsigned i=0; i<limit && in.period[i]; ++i) {
        const Mask bit=Mask{1}<<i;
        if ((phase+i)%in.period[i]==0) out.normal|=bit;
        if ((phase+i)%in.other[i]==0) out.alternate|=bit;
    }
    return out;
}

inline void cpu_table(const Input& in, Table& out) noexcept {
    for (unsigned p=0; p<phases; ++p) out.rows[p]=calculate(in,p);
}

inline bool check(const Input& in, const Table& out) noexcept {
    for (unsigned p=0; p<phases; ++p) {
        const auto r=calculate(in,p);
        if (out.rows[p].normal!=r.normal || out.rows[p].alternate!=r.alternate) return false;
    }
    return true;
}

// The original x86 add instructions wrap before signed idiv. Crossing
// INT32_MAX *inside* a vector invalidates a single modulo-600 index.
inline int phase_of(std::uint32_t seed, std::uint32_t tick, unsigned count) noexcept {
    if (!count || count>limit) return -1;
    const auto first=static_cast<std::int32_t>(seed+tick);
    if (first>std::numeric_limits<std::int32_t>::max()-static_cast<int>(count-1)) return -1;
    const int p=first%int(phases);
    return p<0 ? p+phases : p;
}

template<class Period>
inline bool resolve(const Layout& layout, Mask pending, Period& current, Mask& result) noexcept {
    while (pending) {
        unsigned i=std::countr_zero(pending);
        const int period=current(i);
        if (period==layout.input.other[i]) result ^= Mask{1}<<i;
        else if (period!=layout.input.period[i]) return false;
        pending&=pending-1;
    }
    return true;
}

template<class Period>
inline bool select(const Layout& layout, const Row& row, bool navy,
                   Period&& current, Mask& result) noexcept {
    const Mask allowed=navy ? layout.navy : ~Mask{};
    result=row.normal & allowed;
    return resolve(layout,layout.dynamic & allowed & (row.normal ^ row.alternate),current,result);
}

constexpr bool fits(int used,int capacity,unsigned need) noexcept {
    return used>=0 && capacity>=used && unsigned(capacity-used)>=need;
}

constexpr bool eligible(unsigned role, std::uintptr_t caller, bool nested, int access) noexcept {
    return role<=2u && !nested && access && (caller==0x165be55 || caller==0x165c565);
}

enum class State : unsigned { empty, filling, ready, failed };

// Slots are immutable after publication. No pointer, session data, or dynamic
// period is ever retained. All keys are compared exactly, including order.
struct Slot {
    std::atomic<State> state{};
    Layout layout{};
    Table table{};
    bool claim() noexcept {
        State expected=State::empty;
        return state.compare_exchange_strong(expected,State::filling,std::memory_order_acq_rel);
    }
    void submit(const Layout& key) noexcept {
        layout=key;
    }
    bool finish(bool success) noexcept {
        if (success) success=check(layout.input,table);
        state.store(success ? State::ready : State::failed,std::memory_order_release);
        return success;
    }
};

// A worker may read only the published layout and the caller's copied scalar inputs.
struct NavyQuery {
    const Slot* slot{};
    std::uint64_t generation{};
    std::uint32_t seed{}, tick{};
    bool operator==(const NavyQuery&) const = default;
};

struct NavyPlan {
    NavyQuery source{};
    Mask due{}, pending{};
};

inline NavyPlan prepare_navy(NavyQuery q) noexcept {
    if (!q.slot || q.slot->state.load(std::memory_order_acquire)!=State::ready) return {};
    const auto& layout=q.slot->layout;
    const int phase=phase_of(q.seed,q.tick,layout.count);
    if (phase<0) return {};
    const auto& row=q.slot->table.rows[phase];
    return {q,layout.navy & row.normal,layout.navy & (row.normal ^ row.alternate)};
}

// Caller rechecks the exact layout and live state in formation order, before any output.
template<class Period>
inline bool select_navy(const NavyPlan& plan, NavyQuery now, unsigned role,
                        std::uintptr_t caller, bool nested, int access, int capacity,
                        Period&& current, Mask& result) noexcept {
    if (caller!=0x165be55 || !eligible(role,caller,nested,access) ||
        !now.slot || plan.source!=now) return false;
    Mask due=plan.due;
    if (!resolve(now.slot->layout,plan.pending,current,due) ||
        !fits(0,capacity,std::popcount(due))) return false;
    result=due;
    return true;
}
} // namespace v3::action_batch
