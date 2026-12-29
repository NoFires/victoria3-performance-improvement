#include "features.hpp"
#include "read.hpp"
#include "runtime.hpp"
#include "unit_number.hpp"
#include <atomic>
#include <cstdlib>

namespace v3mac::unit_number {
namespace {

using Generate = void (*)(const void* manager, void* unit);
using Lookup = const void* (*)(const std::uint32_t* ref);
Generate target, native;
Lookup lookup_unit, lookup_country;

std::uint64_t shadow = 0;  // compare every Nth call with the native result; 0 = never
thread_local std::uint64_t turn = 0;
std::atomic<std::uint64_t> fast, fallback, checked, mismatched;

// A unit's number in the component table, or null where the native code would assert.
std::int32_t* number_of(std::uint32_t id) {
    const auto* table = *at<const std::uint8_t* const*>(0x106c66498);
    const std::uint32_t index = id & 0xffffff;
    if (index >= read<std::uint64_t>(table, 8) || !(read<const std::uint64_t*>(table, 0)[index / 64] >> index % 64 & 1))
        return nullptr;
    auto* page = read<std::uint8_t* const*>(table, 0x18)[id >> 10 & 0x3fff];
    return reinterpret_cast<std::int32_t*>(page + (id & 0x3ff) * 0x60);
}

// The number and where the native code stores it. False if the native path has to run.
bool choose(const void* unit, std::int32_t*& out, std::int32_t& number) {
    const auto id = read<std::uint32_t>(unit, 8);
    const auto ref = read<std::uint32_t>(unit, 0x48);
    const void* country = lookup_country(&ref);
    const auto count = read<std::int32_t>(country, 0x3bc);
    out = number_of(id);
    if (!out || count < 0) return false;
    const auto* units = read<const std::uint32_t*>(country, 0x3b0);
    Search search(static_cast<std::size_t>(count));
    for (std::int32_t i = 0; i < count; ++i) {
        const auto other = read<std::uint32_t>(lookup_unit(units + i), 8);
        if (other == id) continue;
        const auto* used = number_of(other);
        if (!used) return false;
        search.add(*used);
    }
    number = search.result();
    return true;
}

void generate(const void* manager, void* unit) {
    std::int32_t* out;
    std::int32_t number;
    if (multiplayer() || !choose(unit, out, number)) {
        fallback.fetch_add(1, std::memory_order_relaxed);
        return native(manager, unit);
    }
    fast.fetch_add(1, std::memory_order_relaxed);
    if (!shadow || ++turn % shadow) {
        *out = number;
        return;
    }
    native(manager, unit);  // the native number stays
    checked.fetch_add(1, std::memory_order_relaxed);
    if (*out != number && mismatched.fetch_add(1, std::memory_order_relaxed) < 20)
        log("unit_number MISMATCH native=%d ours=%d", *out, number);
}

} // namespace

void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks) {
    const char* every = std::getenv("V3PERF_SHADOW");
    shadow = every ? std::strtoull(every, nullptr, 10) : 0;
    symbols.push_back({"__ZNK7TPdxRefI11CCombatUnitE6LookupEv", reinterpret_cast<void**>(&lookup_unit)});
    symbols.push_back({"__ZNK7TPdxRefI8CCountryE6LookupEv", reinterpret_cast<void**>(&lookup_country)});
    symbols.push_back({"__ZNK18CCombatUnitManager18GenerateUnitNumberER11CCombatUnit", reinterpret_cast<void**>(&target)});
    hooks.push_back({&target, reinterpret_cast<void*>(generate), reinterpret_cast<void**>(&native)});
}

void report() {
    const auto hits = fast.load(), others = fallback.load();
    log("unit_number calls=%llu fast=%llu fallback=%llu checked=%llu mismatched=%llu",
        hits + others, hits, others, checked.load(), mismatched.load());
}

} // namespace v3mac::unit_number
