#include "features.hpp"
#include "profession_cap.hpp"
#include "read.hpp"
#include "runtime.hpp"
#include <cstdlib>

namespace v3mac::profession_cap {
namespace {

using Capacity = std::int32_t (*)(const void* building);
Capacity target, native;
Cache cache;

std::uint64_t shadow = 0;  // compare every Nth hit with the native result; 0 = never
thread_local std::uint64_t turn = 0;
bool count = false;
std::atomic<std::uint64_t> fast, fallback, checked, mismatched;

std::int32_t capacity(const void* building) {
    const auto people = read<std::int64_t>(building, 0x38);
    const Defines now{*at<const volatile std::int32_t*>(0x106dd71f8), *at<const volatile std::int32_t*>(0x106dd71e0)};
    const bool covered = !multiplayer() && cache.covers(people, now);
    std::int32_t value;
    if (!covered || !cache.find(people, value)) {
        if (count) fallback.fetch_add(1, std::memory_order_relaxed);
        value = native(building);
        if (covered && read<std::int64_t>(building, 0x38) == people) cache.store(people, value);
        return value;
    }
    if (count) fast.fetch_add(1, std::memory_order_relaxed);
    if (!shadow || ++turn % shadow) return value;
    const auto expected = native(building);
    checked.fetch_add(1, std::memory_order_relaxed);
    if (expected != value && mismatched.fetch_add(1, std::memory_order_relaxed) < 20)
        log("profession_cap MISMATCH people=%lld native=%d ours=%d", people, expected, value);
    return expected;
}

} // namespace

void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks) {
    const char* every = std::getenv("V3PERF_SHADOW");
    shadow = every ? std::strtoull(every, nullptr, 10) : 0;
    count = counting();
    symbols.push_back({"__ZNK9CBuilding29CalculateMaxPopsPerProfessionEv", reinterpret_cast<void**>(&target)});
    hooks.push_back({&target, reinterpret_cast<void*>(capacity), reinterpret_cast<void**>(&native)});
}

void report() {
    const auto hits = fast.load(), others = fallback.load();
    log("profession_cap calls=%llu fast=%llu fallback=%llu checked=%llu mismatched=%llu",
        hits + others, hits, others, checked.load(), mismatched.load());
}

} // namespace v3mac::profession_cap
