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
constexpr uintptr_t targets[]{0x1479af0, 0xde1d70, 0xa9d5c0, 0xa9ef00};
size_t installed{}, fail_at{};
unsigned calls{};
bool expected{}, nested{};
auto& role_byte = base[0x5c9d578];

void travel() {
    auto* frame = jd::Rebuild::current;
    assert(frame && !jd::combat_scope());
    unsigned char mgr[0xb0]{}, app[0x610]{}, slots[64]{};
    auto* db = mgr+0x10;
    auto put = [](auto* addr, auto value) { std::memcpy(addr, &value, sizeof(value)); };
    put(base+0x54658c8, 2);
    put(base+0x5c70d70, app);
    put(app+0x5d8, GetCurrentThreadId());
    put(app+0x5dc, 1);
    put(base+0x5c3fa90, db);
    put(base+0x5ca9008, base+1);
    put(db+0x20, slots);
    put(db+0x2c, 4u);
    put(slots+24, base+2);
    put(slots+40, base+1);
    put(slots+56, base+3);
    unsigned ids[]{3, 0, 1, 2, 0x1000001, 3};
    jd::StateList src{ids, 6, 6};
    const auto view = [&] { return jd::travel_view(mgr, &src, base+0xcbae92); };
    assert(jd::travel_view(mgr, &src, base+0xcbae93) == &src);
    role_byte = 1;
    assert(view() == &src);
    role_byte = 2;
    put(app+0x5dc, 0);
    assert(view() == &src);
    put(app+0x5dc, 1);
    const auto* out = view();
    assert(out != &src && out->size == 3 && !frame->storage);
    {
        jd::Rebuild inner;
        assert(view() == &src);
    }
    assert(jd::Rebuild::current == frame && out->size == 3);
    assert(out->ids[0] == 3 && out->ids[1] == 1 && out->ids[2] == 3);
    assert(src.size == 6 && ids[1] == 0 && ids[2] == 1 && ids[4] == 0x1000001);
    src.size = 1;
    assert(view() == &src);
    src.ids++;
    assert(view()->size == 0);
    unsigned many[32]{};
    many[31] = 3;
    src = {many,32,32};
    out = view();
    assert(out != &src && out->size == 1 && out->ids[0] == 3 && !frame->storage);
    for (unsigned i = 0; i < 17; ++i) many[i] = 1;
    many[31] = 0;
    out = view();
    assert(out->size == 17 && out->ids == many && !frame->storage); // Invalid suffix only.
    many[0] = 0;
    many[31] = 3;
    out = view();
    assert(out->size == 17 && out->ids[16] == 3 && frame->storage && frame->storage_cap == 17);
    for (unsigned i = 0; i < 16; ++i) assert(out->ids[i] == 1);
    many[0] = 3;
    out = view();
    assert(out->size == 18 && out->ids[0] == 3 && out->ids[17] == 3 && frame->storage_cap == 18);
    auto* const buf_ptr = frame->storage.get();
    src = {ids, 6, 6};
    assert(view()->size == 3 && frame->view.ids == frame->small && frame->storage_cap == 18);
    unsigned medium[24]{};
    for (unsigned i = 0; i < 16; ++i) medium[i] = 1;
    medium[23] = 3;
    src = {medium, 24, 24};
    assert(view()->size == 17 && frame->view.ids == buf_ptr && frame->storage_cap == 18);
    src = {many, 32, 32};
    assert(view()->size == 18 && frame->view.ids == buf_ptr && frame->storage_cap == 18);
    ++sr::g_session_gen;
    assert(view() == &src);
    --sr::g_session_gen;
}

void WINAPI original(void* self) {
    ++calls;
    assert(jd::combat_scope() == expected);
    if (calls == 12) travel();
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
    add(jd::states_hook);
    for (const auto& s : jd::travel_sites) add(s);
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
    reject(jd::states_hook.rva+23);
    for (const auto& s : jd::travel_sites) reject(s.rva+23);
    for (const auto& s : cj::checks) reject(s.rva+23);
    reject(0x46ba240);
    for (fail_at = 0; fail_at < std::size(targets); ++fail_at) {
        assert(!jd::prepare_rebuild(base) && !installed);
        assert(!jd::orig_rebuild && !jd::orig_states && !jd::orig_combat && !jd::orig_primary);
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
    auto& previous = sr::history[(gen-1) % sr::history_size];
    assert(!jd::ordinary_join(gen));
    previous = ((gen-1-sr::history_size) << 40) | static_cast<unsigned char>(sr::Reset::joined);
    assert(!jd::ordinary_join(gen));
    previous = ((gen-1) << 40) | static_cast<unsigned char>(sr::Reset::resync);
    jd::on_rebuild(base);
    assert(calls == 12 && !jd::Rebuild::current);
    previous = ((gen-1) << 40) | static_cast<unsigned char>(sr::Reset::joined);
    sr::resync_pending.store(true, std::memory_order_release);
    assert(!jd::ordinary_join(gen));
    sr::resync_pending.store(false, std::memory_order_release);
    sr::history[1 % sr::history_size].store(0, std::memory_order_release);
    assert(jd::ordinary_join(2));
    expected = nested = true;
    try {
        jd::on_rebuild(base);
        assert(false);
    } catch (int e) { assert(e == 7); }
    assert(calls == 14 && !jd::Rebuild::current && !jd::combat_scope());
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
    std::puts("join_rebuild: 4 hooks, signatures, rollback, host scope, travel view, nesting and unwind OK");
}
