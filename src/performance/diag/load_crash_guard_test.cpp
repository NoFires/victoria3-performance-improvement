#include "load_crash_guard.hpp"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>
#include <cstring>

namespace lg = v3::load_crash_guard;

namespace {

int g_sentinel = 111;
int g_normal = 222;
int g_regions = 333;
unsigned g_orig_calls = 0;

const void* WINAPI fake_orig(const void* self) {
    ++g_orig_calls;
    return self ? self : &g_normal;
}

void put_ptr(unsigned char* base, std::size_t off, const void* p) {
    std::memcpy(base + off, &p, sizeof(p));
}

} // namespace

int main() {
    assert(lg::env_enabled(nullptr));
    assert(lg::env_enabled(""));
    assert(lg::env_enabled("1"));
    assert(lg::env_enabled("00"));
    assert(!lg::env_enabled("0"));

    // Allocate synthetic slots at the exact RVAs via VirtualAlloc (MEM_RESERVE + page commits).
    constexpr std::size_t kSpan = 0x5cb0000u;
    auto* img = static_cast<unsigned char*>(
        VirtualAlloc(nullptr, kSpan, MEM_RESERVE, PAGE_READWRITE));
    assert(img != nullptr);
    assert(VirtualAlloc(img + (lg::kRvaAppPtr & ~0xfffULL), 0x1000, MEM_COMMIT, PAGE_READWRITE));
    assert(VirtualAlloc(img + (lg::kRvaInvalidSentinelPtr & ~0xfffULL), 0x1000, MEM_COMMIT, PAGE_READWRITE));

    alignas(16) unsigned char fake_app[0x700]{};
    alignas(16) unsigned char fake_logic[0x200]{};

    lg::g_image = img;
    lg::g_orig = fake_orig;
    lg::g_hooked = true;
    lg::g_guarded.store(0);
    g_orig_calls = 0;

    // 1. app == nullptr, sentinel == nullptr -> passthrough to orig.
    assert(lg::try_sentinel(img) == nullptr);
    assert(lg::hook_resolve_state_region(&g_normal) == &g_normal);
    assert(g_orig_calls == 1 && lg::guarded_count() == 0);

    // 2. app == nullptr, sentinel != nullptr -> guarded.
    put_ptr(img, lg::kRvaInvalidSentinelPtr, &g_sentinel);
    assert(lg::hook_resolve_state_region(&g_normal) == &g_sentinel);
    assert(g_orig_calls == 1 && lg::guarded_count() == 1);

    // 3. app != nullptr, logic == nullptr -> guarded.
    put_ptr(img, lg::kRvaAppPtr, fake_app);
    assert(lg::hook_resolve_state_region(&g_normal) == &g_sentinel);
    assert(g_orig_calls == 1 && lg::guarded_count() == 2);

    // 4. logic != nullptr, state_regions == nullptr -> guarded.
    put_ptr(fake_app, lg::kOffAppLogic, fake_logic);
    assert(lg::hook_resolve_state_region(&g_normal) == &g_sentinel);
    assert(g_orig_calls == 1 && lg::guarded_count() == 3);

    // 5. All initialized -> untouched passthrough to orig.
    put_ptr(fake_logic, lg::kOffLogicStateRegions, &g_regions);
    assert(lg::try_sentinel(img) == nullptr);
    assert(lg::hook_resolve_state_region(&g_normal) == &g_normal);
    assert(g_orig_calls == 2 && lg::guarded_count() == 3);

    // 6. Summary formatting and truncation safety.
    char buf[128]{};
    const std::size_t n = lg::format_summary(buf, sizeof(buf));
    assert(n > 0 && std::strcmp(buf, "[load_crash_guard] hook=1 guarded=3\n") == 0);
    assert(lg::format_summary(buf, 8) == 0 && buf[0] == '\0');
    assert(lg::format_summary(nullptr, 16) == 0);

    // 7. Reload in the same process: neither readiness nor the sentinel survives teardown.
    int next_sentinel = 444;
    put_ptr(fake_app, lg::kOffAppLogic, nullptr);
    put_ptr(img, lg::kRvaInvalidSentinelPtr, nullptr);
    assert(lg::hook_resolve_state_region(&g_regions) == &g_regions);
    put_ptr(img, lg::kRvaInvalidSentinelPtr, &next_sentinel);
    assert(lg::hook_resolve_state_region(&g_regions) == &next_sentinel);
    put_ptr(fake_app, lg::kOffAppLogic, fake_logic);
    assert(lg::hook_resolve_state_region(&g_regions) == &g_regions);
    assert(g_orig_calls == 4 && lg::guarded_count() == 4);

    VirtualFree(img, 0, MEM_RELEASE);
    std::puts("PASS load_crash_guard_test: null app/logic/regions guard, sentinel fallback, passthrough, summary");
    return 0;
}
