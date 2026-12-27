#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <cassert>
#include <cstdio>
#include <iterator>
#include "combat_join.hpp"
#include "join_deflate.hpp"

// Exercise the real detours against a synthetic image without modifying executable memory.
namespace {
alignas(8) unsigned char base[0x5d08754]{};
uintptr_t caller = 0xf9cd2d;
}
#undef NOMINMAX
#define __builtin_return_address(depth) (base + caller)
#include "join_deflate.cpp"
#undef __builtin_return_address

namespace jd = v3::join_deflate;
namespace cj = v3::combat_join;
namespace sr = v3::session_reset;

namespace {
constexpr uintptr_t targets[]{0x1479af0, 0xa9d5c0, 0xa9ef00};
size_t installed{}, fail_at{};
unsigned calls{};
bool expected{}, nested{};
auto& role_byte = base[0x5c9d578];

void WINAPI original(void* self) {
    ++calls;
    assert(jd::combat_scope() == expected);
    if (!expected) return;
    assert(self == base);
    expected = false;
    if (nested) {
        jd::on_rebuild(base);
        assert(jd::combat_scope());
    }
    role_byte = 1;
    assert(!jd::combat_scope());
    role_byte = 2;
    ++sr::g_session_gen;
    assert(!jd::combat_scope());
    throw 7;
}

void signatures() {
    auto add = [](const sr::Signature& s) { std::memcpy(base+s.rva, s.bytes, 24); };
    add(jd::rebuild_hook);
    add(jd::rebuild_site);
    for (const auto& s : cj::checks) add(s);
    auto link = [](uintptr_t offset, unsigned char* value) {
        std::memcpy(base+offset, &value, sizeof(value));
    };
    link(0x46ba240, base+0x67c300);
    link(0x46ba250, base+0x727c60);
    link(0x46e69d8, base+0x67c300);
    link(0x46e69e8, base+0x72a0e0);
    assert(cj::verified(base));
    assert(!jd::prepare_rebuild(nullptr));
    fail_at = std::size(targets);
    auto reject = [](uintptr_t offset) {
        base[offset] ^= 1;
        assert(!jd::prepare_rebuild(base) && !installed);
        base[offset] ^= 1;
    };
    reject(jd::rebuild_hook.rva+23);
    reject(jd::rebuild_site.rva+23);
    for (const auto& s : cj::checks) reject(s.rva+23);
    reject(0x46ba240);
    for (fail_at = 0; fail_at < std::size(targets); ++fail_at) {
        assert(!jd::prepare_rebuild(base) && !installed);
        assert(!jd::orig_rebuild && !jd::orig_combat && !jd::orig_primary);
    }
    assert(jd::prepare_rebuild(base) && installed == std::size(targets));
}

void scope() {
    constexpr uint64_t gen = 37;
    const auto event = (gen << 40) | (uint64_t(GetCurrentThreadId()) << 8) |
                       static_cast<unsigned char>(sr::Reset::hotjoin);
    auto& slot = sr::history[gen % sr::history_size];
    sr::g_session_gen = gen;
    slot = event;
    sr::active_hotjoins = 1;
    for (auto role : {0,1,3,255}) {
        role_byte = static_cast<unsigned char>(role);
        jd::on_rebuild(base);
    }
    role_byte = 2;
    jd::on_rebuild(nullptr);
    ++caller;
    jd::on_rebuild(base);
    --caller;
    for (auto mask : {1ULL, 1ULL << 8, 1ULL << 40}) {
        slot = event ^ mask;
        jd::on_rebuild(base);
    }
    slot = event;
    for (auto count : {0,2}) {
        sr::active_hotjoins = count;
        jd::on_rebuild(base);
    }
    assert(calls == 11 && !jd::combat_scope());
    sr::active_hotjoins = 1;
    expected = nested = true;
    try {
        jd::on_rebuild(base);
        assert(false);
    } catch (int e) { assert(e == 7); }
    assert(calls == 13 && !jd::Rebuild::current && !jd::combat_scope());
    unsigned long long out[4]{1,1,1,1};
    jd::combat_stats(out);
    for (auto v : out) assert(!v);
}
} // namespace

MH_STATUS WINAPI MH_CreateHook(void* target, void* detour, void** orig) {
    assert(installed < std::size(targets) && target == base+targets[installed]);
    if (installed == fail_at) return MH_ERROR_UNSUPPORTED_FUNCTION;
    *orig = installed ? detour : reinterpret_cast<void*>(original);
    ++installed;
    return MH_OK;
}

MH_STATUS WINAPI MH_RemoveHook(void* target) {
    assert(installed && target == base+targets[installed-1]);
    --installed;
    return MH_OK;
}

int main() {
    signatures();
    scope();
    std::puts("join_rebuild: 3 hooks, signature checks, rollback, host scope, nesting and unwind OK");
}
