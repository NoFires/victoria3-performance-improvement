#include "features.hpp"
#include "migration_lookup.hpp"
#include "runtime.hpp"
#include <atomic>
#include <cstdlib>

namespace v3mac::migration_lookup {
namespace {

// Table is larger than 16 bytes, so it is returned through x8 like the native map.
using Get = Table (*)(const void* countries, const std::uint32_t* country, const Table* missing);
Get target, native;

std::uint64_t shadow = 0;  // compare every Nth call with the native result; 0 = never
thread_local std::uint64_t turn = 0;
bool count = false;
std::atomic<std::uint64_t> fast, fallback, checked, mismatched;

Table get_value_or(const void* countries, const std::uint32_t* country, const Table* missing) {
    // Only the calls at 100c45c50 and 100c46090 are known to read the slots and release them at once.
    const void* caller = __builtin_return_address(0);
    Table view;
    if ((caller != at<void*>(0x100c45c54) && caller != at<void*>(0x100c46094)) || multiplayer() ||
        !borrow(read<Table>(countries, 0), *country, view)) {
        if (count) fallback.fetch_add(1, std::memory_order_relaxed);
        return native(countries, country, missing);
    }
    if (count) fast.fetch_add(1, std::memory_order_relaxed);
    if (!shadow || ++turn % shadow) return view;
    const Table copy = native(countries, country, missing);
    checked.fetch_add(1, std::memory_order_relaxed);
    if (!same(copy, view) && mismatched.fetch_add(1, std::memory_order_relaxed) < 20)
        log("migration_lookup MISMATCH country=%u native=%d ours=%d", *country, copy.count, view.count);
    return copy;  // the caller releases it, as without the patch
}

} // namespace

void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks) {
    const char* every = std::getenv("V3PERF_SHADOW");
    shadow = every ? std::strtoull(every, nullptr, 10) : 0;
    count = counting();
    symbols.push_back({"__ZNK15CPdxHashMapBaseI18CPdxRobinHoodTableN12NPdxMapEntry9SMapEntryE7TPdxRefI8CCountryE16CPdxUnorderedMapIS3_I8CCultureEi8SPdxHashIS8_vENSt3__18equal_toIS8_EEENS1_12SEntryHasherIS9_IS5_vENS2_IS5_SE_EEEENS1_12SEntryEqualsINSC_IS5_EESH_EEE10GetValueOrIS5_EESE_RKT_OSE_",
                       reinterpret_cast<void**>(&target)});
    hooks.push_back({&target, reinterpret_cast<void*>(get_value_or), reinterpret_cast<void**>(&native)});
}

void report() {
    const auto hits = fast.load(), others = fallback.load();
    log("migration_lookup calls=%llu fast=%llu fallback=%llu checked=%llu mismatched=%llu",
        hits + others, hits, others, checked.load(), mismatched.load());
}

} // namespace v3mac::migration_lookup
