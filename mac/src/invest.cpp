#include "features.hpp"
#include "frozen_memo.hpp"
#include "runtime.hpp"
#include <cstdlib>

// After every single private investment the AI scores all its candidate buildings again, in every
// state. Scoring only reads the game state, and these four queries do not depend on the building
// being scored, so one answer per scoring pass is enough.
namespace v3mac::invest {
namespace {

using Score = void (*)(void*, int);
using Arable = int (*)(const void*, int);
using QueueTypes = int (*)(const void*, const void*);
using Journal = std::uint32_t (*)(const void*, const void*, const void*);
using Rights = bool (*)(const void*, std::uint32_t);
Score native_score;
Arable native_arable;
QueueTypes native_queue_types;
Journal native_journal;
Rights native_rights;

Freeze freeze;
std::uint64_t shadow;
bool count;
std::atomic<std::uint64_t> passes, checked, mismatched;

template<unsigned Bits>
struct Query {
    const char* name;
    FrozenMemo<Bits> memo;
    std::atomic<std::uint64_t> hits{0}, misses{0};

    template<class Native>
    std::uint64_t operator()(std::uint64_t a, std::uint64_t b, Native native) {
        const auto period = freeze.period();
        if (!period) return native();
        bool hit;
        const std::uint64_t value = memo.get(period, a, b, hit, native);
        if (!count) return value;
        const auto n = (hit ? hits : misses).fetch_add(1, std::memory_order_relaxed);
        if (hit && shadow && n % shadow == 0) {
            checked.fetch_add(1, std::memory_order_relaxed);
            if (const std::uint64_t expected = native(); expected != value && mismatched.fetch_add(1, std::memory_order_relaxed) < 20)
                log("invest MISMATCH %s native=%llu ours=%llu", name, expected, value);
        }
        return value;
    }
};
Query<14> arable{"arable", {}}, queue_types{"queue_types", {}};
Query<12> journal{"journal", {}}, rights{"rights", {}};

std::uint64_t key(const void* p) { return reinterpret_cast<std::uint64_t>(p); }

void on_score(void* ai, int mode) {
    if (multiplayer()) return native_score(ai, mode);
    passes.fetch_add(1, std::memory_order_relaxed);
    freeze.enter();
    native_score(ai, mode);
    freeze.leave();
}
int on_arable(const void* state, int kind) {
    return static_cast<int>(arable(key(state), static_cast<std::uint32_t>(kind), [&] {
        return static_cast<std::uint32_t>(native_arable(state, kind)); }));
}
int on_queue_types(const void* queue, const void* state) {
    return static_cast<int>(queue_types(key(queue), key(state), [&] {
        return static_cast<std::uint32_t>(native_queue_types(queue, state)); }));
}
std::uint32_t on_journal(const void* manager, const void* country, const void* type) {
    // There is one manager, so the pair identifies the answer.
    return static_cast<std::uint32_t>(journal(key(country), key(type), [&] { return native_journal(manager, country, type); }));
}
bool on_rights(const void* country, std::uint32_t other) {
    return rights(key(country), other, [&] { return std::uint32_t{native_rights(country, other)}; }) != 0;
}

} // namespace

void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks) {
    static void* targets[5];
    const char* every = std::getenv("V3PERF_SHADOW");
    shadow = every ? std::strtoull(every, nullptr, 10) : 0;
    count = counting();
    auto hook = [&, i = 0](const char* name, auto* replacement, auto& native) mutable {
        symbols.push_back({name, &targets[i]});
        hooks.push_back({&targets[i++], reinterpret_cast<void*>(replacement), reinterpret_cast<void**>(&native)});
    };
    hook("__ZN10CCountryAI39SetPotentialPrivateInvestmentPrioritiesE23ESpendingPriorityUpdate", on_score, native_score);
    hook("__ZNK6CState21CalcNumUsedArableLandE19EFreeArableLandCalc", on_arable, native_arable);
    hook("__ZNK18CConstructionQueue21CountNumBuildingTypesERK6CState", on_queue_types, native_queue_types);
    hook("__ZNK20CJournalEntryManager15GetJournalEntryERK8CCountryPK17CJournalEntryType", on_journal, native_journal);
    hook("__ZNK8CCountry19HasInvestmentRightsE7TPdxRefIS_E", on_rights, native_rights);
}

void report() {
    const auto line = [](const auto& q) { log("invest %-11s hits=%llu misses=%llu", q.name, q.hits.load(), q.misses.load()); };
    log("invest passes=%llu checked=%llu mismatched=%llu", passes.load(), checked.load(), mismatched.load());
    line(arable); line(queue_types); line(journal); line(rights);
}

} // namespace v3mac::invest
