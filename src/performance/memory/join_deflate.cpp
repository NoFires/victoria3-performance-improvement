#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <iterator>
#include <memory>
#include "join_deflate.hpp"
#include "../scheduling/mp_state.hpp"
#include "../population/migration_commit.hpp"
#ifdef V3_PROFILE
#include <wincrypt.h>
#include "save_capacity.hpp"
#include "stream_save.hpp"
#include "../ai/mp_unlock.hpp"
#endif
#include "combat_join.hpp"

namespace v3::join_deflate {
namespace {
using Byte = unsigned char;
using Save = void (WINAPI*)(void*);
Save orig_rebuild;
Byte* image;
#ifdef V3_PROFILE
using Pack = void (WINAPI*)(void*, void*);
using Zip = bool (WINAPI*)(Byte*, Byte*, const void*, int, int);
Save orig_save;
Save orig_local;
Pack orig_pack;
Zip orig_zip;
thread_local Scope scope{};
std::atomic<uint64_t> fast{}, hits{}, misses{}, bypass{};
std::atomic<uint64_t> bad_role{}, bad_scope{}, bad_gen{}, bad_args{};
std::atomic<uint64_t> bad_gen_args{};
std::atomic<uint64_t> fresh{};
std::atomic<unsigned> trace_state{};
GenerationTrace trace{};
std::atomic<uint64_t> fast_qpc{}, fallback_qpc{}, zip_valid{}, raw_bytes{}, deflate_bytes{};
std::atomic_flag busy{};
Key previous{};
Stage save_stage, pack_stage, zip_stage, sha_stage;
#endif
combat_join::Eval orig_combat;
combat_join::Primary orig_primary;
std::atomic<uint64_t> combat_main{}, combat_other{}, combat_fallback{}, combat_cold{};
struct StateList { const unsigned* ids; int capacity, size; };
static_assert(offsetof(StateList, size) == 12);
using States = const StateList* (WINAPI*)(const Byte*, const void*);
States orig_states;
struct Rebuild {
    static inline thread_local Rebuild* current{};
    Rebuild* outer = current;
    uint64_t gen{}, main{}, other{}, fallback{}, cold{};
    uint64_t resync{};
    unsigned small[16];
    std::unique_ptr<unsigned[]> storage;
    int storage_cap{};
    StateList view{};
    bool busy{};
    Rebuild() noexcept { current = this; }
    ~Rebuild() noexcept {
        current = outer;
        if (!gen) return;
        combat_main.fetch_add(main, std::memory_order_relaxed);
        combat_other.fetch_add(other, std::memory_order_relaxed);
        combat_fallback.fetch_add(fallback, std::memory_order_relaxed);
        combat_cold.fetch_add(cold, std::memory_order_relaxed);
    }
};

uint8_t role() noexcept {
    return v3::mp_state::role_relaxed(image);
}

// A resync also issues a hotjoin command. Keep its rebuild on the original combat path.
bool ordinary_join(uint64_t gen, Rebuild* frame = nullptr) noexcept {
    using namespace session_reset;
    if (resync_pending.load(std::memory_order_acquire)) {
        if (frame) frame->resync = gen;
        return false;
    }
    const auto previous = history[(gen-1) % history_size].load(std::memory_order_acquire);
    if (gen == 2 && !previous) return true;
    if (!previous || (previous >> 40) != gen-1) return false;
    if (static_cast<Reset>(previous) != Reset::resync) return true;
    if (frame) frame->resync = gen;
    return false;
}

// Only the travel rebuild at 0xcbae92 consumes this view. It takes [0] and [12]
// immediately and walks the IDs synchronously. Never change the manager's vector.
const StateList* travel_view(const Byte* mgr, const StateList* list, const void* caller) noexcept {
    using namespace migration_commit;
    if (caller != image+0xcbae92 || !mgr || !list) return list;
    auto* f = Rebuild::current;
    if (!f || !f->resync || role() != 2 || f->resync != session_reset::generation() ||
        !on_command_thread(f->resync, GetCurrentThreadId())) return list;
    const auto app = load_u<const Byte*>(image+0x5c70d70);
    const auto db = load_u<const Byte*>(image+rva_states_tbl);
    const auto sentinel = load_u<const Byte*>(image+rva_null_state);
    if (!app || load_u<int>(image+0x54658c8) != 2 ||
        load_u<DWORD>(app+0x5d8) != GetCurrentThreadId() || load_u<int>(app+0x5dc) <= 0 ||
        db != mgr+16 || !load_u<const void*>(db+0x20) || !sentinel ||
        !list->ids || list->size <= 0 || list->size > list->capacity) return list;
    const int small = static_cast<int>(std::size(f->small));
    unsigned* ids = nullptr;
    int kept = 0;
    for (int i = 0; i < list->size; ++i) {
        const auto id = list->ids[i];
        if (lookup_id_table(db,id,sentinel) == sentinel) continue;
        if (kept != i) {
            // An invalid suffix needs only a shorter view. Materialize the
            // prefix on the first gap, spilling only on the 17th live ID.
            if (!ids || (ids == f->small && kept == small)) {
                const auto* prefix = ids ? ids : list->ids;
                ids = f->small;
                if (kept >= small) {
                    const int limit = kept + (list->size - i);
                    if (limit > f->storage_cap) {
                        f->storage.reset();
                        f->storage.reset(new (std::nothrow) unsigned[limit]);
                        if (!f->storage) { f->storage_cap = 0; f->view = {}; return list; }
                        f->storage_cap = limit;
                    }
                    ids = f->storage.get();
                }
                std::memcpy(ids, prefix, kept*sizeof(unsigned));
            }
            ids[kept] = id;
        }
        ++kept;
    }
    if (kept == list->size) return list;
    f->view = {ids ? ids : list->ids, kept, kept};
    return &f->view;
}

const StateList* WINAPI on_states(const Byte* mgr, const void* region) {
    const auto* list = orig_states(mgr,region);
    return travel_view(mgr, list, __builtin_return_address(0));
}

#ifdef V3_PROFILE
uint64_t now_qpc() noexcept {
    LARGE_INTEGER q{};
    return QueryPerformanceCounter(&q) && q.QuadPart > 0 ? static_cast<uint64_t>(q.QuadPart) : 0;
}

// Both native callbacks take one pointer and return void. Time the command thread only.
template<uintptr_t Return, Save& original, Stage& stage>
void WINAPI on_h_phase(void* self) {
    Rebuild rebuild;
    const auto ret = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) - reinterpret_cast<uintptr_t>(image);
    if (ret != Return || !self || role() != 2) return original(self);
    const auto gen = session_reset::generation();
    const auto tid = GetCurrentThreadId();
    if (!on_command_thread(gen, tid)) return original(self);
    if constexpr (Return == 0xf9cd2d)
        if (!rebuild.outer && ordinary_join(gen, &rebuild) && mp_unlock::enabled(mp_unlock::kUnlockJoinCombat))
            rebuild.gen = gen;
    struct Timer {
        uint64_t gen, start;
        uint32_t tid;
        bool done{};
        ~Timer() noexcept {
            const auto end = now_qpc();
            const bool same = role() == 2 && gen == session_reset::generation() && on_command_thread(gen, tid);
            stage.record(same ? start : 0, end, done);
        }
    } timer{gen, now_qpc(), tid};
    original(self);
    timer.done = true;
}
#else
void WINAPI on_rebuild(void* self) {
    Rebuild rebuild;
    const auto ret = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) - reinterpret_cast<uintptr_t>(image);
    if (!rebuild.outer && self && ret == 0xf9cd2d && role() == 2) {
        const auto gen = session_reset::generation();
        if (on_command_thread(gen, GetCurrentThreadId()) && ordinary_join(gen, &rebuild)) rebuild.gen = gen;
    }
    orig_rebuild(self);
}
#endif

struct CombatGuard {
    bool& flag;
    explicit CombatGuard(bool& f) : flag(f) { flag = true; }
    ~CombatGuard() { flag = false; }
};

using combat_join::Word;
using combat_join::Q;
Q* WINAPI on_primary(Byte* unit, Q* out, Word a, Word b, Word c, Word d, Word e, Word f, Word g, Word h,
                     Q minimum, Q scale, Byte* text, Byte* extra) {
    using namespace combat_join;
    const auto native = [&] { return orig_primary(unit, out, a, b, c, d, e, f, g, h, minimum, scale, text, extra); };
    auto* frame = Rebuild::current;
    if (!frame || !frame->gen || frame->busy) return native();
    CombatGuard guard(frame->busy);
    const auto ret = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) - reinterpret_cast<uintptr_t>(image);
    const Keys keys{a,b,c,d,e,f,g,h};
    if (!text && primary(ret) && unit && out && combat_scope() && keys.active()) {
        if (ready(image)) {
            Q value;
            if (calculate(Native{image}, unit, &value, keys.left(), keys.right(), extra, 0)) {
                *out = scaled(value, minimum, scale);
                ++frame->main;
                return out;
            }
        } else ++frame->cold;
    }
    ++frame->fallback;
    return native();  // busy keeps the nested 0xa9d5c0 on the original path.
}

combat_join::Q* WINAPI on_combat(Byte* unit, combat_join::Q* out, const combat_join::Range* a,
                               const combat_join::Range* b, Byte* text, Byte* extra, int flags) {
    using namespace combat_join;
    auto* frame = Rebuild::current;
    if (!frame || !frame->gen || frame->busy) return orig_combat(unit, out, a, b, text, extra, flags);
    const auto ret = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) - reinterpret_cast<uintptr_t>(image);
    CombatGuard guard(frame->busy);
    if (!text && known(ret) && unit && out && (flags == 0 || flags == 1) &&
        combat_scope() && valid(a) && valid(b) && (has_key(*a) || has_key(*b))) {
        if (ready(image)) {
            if (auto* result = calculate(Native{image}, unit, out, *a, *b, extra, flags)) {
                ++(ret == 0xa9f0be ? frame->main : frame->other);
                return result;
            }
        } else ++frame->cold;
    }
    ++frame->fallback;
    return orig_combat(unit, out, a, b, text, extra, flags);
}

bool install_combat(Byte* base) {
    if (MH_CreateHook(base + 0xa9d5c0, reinterpret_cast<void*>(on_combat),
                      reinterpret_cast<void**>(&orig_combat)) != MH_OK) return false;
    if (MH_CreateHook(base + 0xa9ef00, reinterpret_cast<void*>(on_primary),
                      reinterpret_cast<void**>(&orig_primary)) != MH_OK) {
        MH_RemoveHook(base + 0xa9d5c0);
        orig_combat = nullptr;
        return false;
    }
    return true;
}

#ifdef V3_PROFILE
template<class T>
T load(const Byte* p) noexcept {
    T value;
    std::memcpy(&value, p, sizeof(value));
    return value;
}

bool date(int32_t& result) noexcept {
    const auto* app = load<const Byte*>(image + 0x5c70d70);
    const Byte* logic = nullptr;
    const auto self = GetCurrentProcess();
    return app && ReadProcessMemory(self, app + 0x608, &logic, sizeof(logic), nullptr) &&
           logic && ReadProcessMemory(self, logic + 8, &result, sizeof(result), nullptr);
}

const save::Buffer* buffer(const Byte* stream) noexcept {
    if (!stream || load<const Byte*>(stream) != image + 0x4b31bc8 ||
        load<uint16_t>(stream + 0x54) != 0) return nullptr;
    const auto* b = load<const save::Buffer*>(stream + 0x38);
    if (!b || b->owner != reinterpret_cast<uintptr_t>(image + 0x5439dc0) ||
        !b->data || b->size <= 0 || b->size > b->capacity || b->data > UINTPTR_MAX - b->capacity)
        return nullptr;
    return b;
}

// join_save_N changes on every transfer. Compare the serialized input and its ZIP CRC.
bool observe(Byte* archive, Byte* input, uint64_t session, int32_t start_date) noexcept {
    if (role() != 2 || session != session_reset::generation()) return false;
    const auto* src = buffer(input);
    const auto* dst = buffer(load<const Byte*>(archive));
    if (!src || !dst || src->size != load<int32_t>(input + 0x4c)) return false;
    const auto* header = reinterpret_cast<const Byte*>(dst->data);
    const auto packed = deflate_size(header, dst->size, src->size);
    if (!packed) return false;
    raw_bytes.fetch_add(src->size, std::memory_order_relaxed);
    deflate_bytes.fetch_add(packed, std::memory_order_relaxed);
    zip_valid.fetch_add(1, std::memory_order_relaxed);
    Key key{session, start_date, load<uint32_t>(header + 14), static_cast<uint32_t>(src->size), {}};
    DWORD n = sizeof(key.sha256);
    int32_t end_date;
    const auto start = now_qpc();
    const bool hashed = CryptHashCertificate2(L"SHA256", 0, nullptr, reinterpret_cast<const Byte*>(src->data),
                                             key.length, key.sha256.data(), &n) && n == key.sha256.size();
    sha_stage.record(start, now_qpc(), hashed);
    if (!hashed || !date(end_date) || end_date != start_date || role() != 2 ||
        session != session_reset::generation() || busy.test_and_set(std::memory_order_acquire))
        return false;
    const bool match = previous == key;
    previous = key;
    busy.clear(std::memory_order_release);
    (match ? hits : misses).fetch_add(1, std::memory_order_relaxed);
    return true;
}

void WINAPI on_save(void* self) {
    if (scope.owner) scope.serial = Serial::spent;
    Restore guard(scope);
    const auto r = role();
    if (guard.can_save(self, r))
        scope = {self, nullptr, session_reset::generation(), 0, r};
    const auto start = now_qpc();
    orig_save(self);
    save_stage.record(start, now_qpc());
}

void WINAPI on_pack(void* self, void* stream) {
    const auto serial = scope.serial;
    scope.serial = Serial::spent;
    Restore guard(scope);
    auto next = guard.saved;
    const auto ret = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) - reinterpret_cast<uintptr_t>(image);
    const auto r = role();
    if (r == 2 && next.pack(self, stream, ret)) {
        next.serial = serial;
        next.pack_role = r;
        next.pack_gen = session_reset::generation();
        scope = next;
    }
    const auto start = now_qpc();
    orig_pack(self, stream);
    pack_stage.record(start, now_qpc());
}

void record_bad_gen(uint64_t gen, uint8_t r, int method, int level, bool args, const char* reason) noexcept {
    if (!args) bad_gen_args.fetch_add(1, std::memory_order_relaxed);
    unsigned empty = 0;
    if (!trace_state.compare_exchange_strong(empty, 1, std::memory_order_relaxed)) return;
    trace = {scope.session, scope.pack_gen, gen, scope.save_role, scope.pack_role, r, method, level, args, reason};
    using namespace session_reset;
    if (gen <= scope.session || gen > max_recorded_gen || gen - scope.session > history_size) {
        trace.resets[0] = trace.same_thread[0] = '?';
    } else {
        const auto tid = GetCurrentThreadId();
        for (unsigned i = 0; i < gen - scope.session; ++i) {
            const auto expected = scope.session + i + 1;
            const auto slot = expected % history_size;
            const auto event = history[slot].load(std::memory_order_acquire);
            const bool known = (event >> 40) == expected;
            trace.resets[i] = known ? static_cast<char>(event & 255u) : '?';
            trace.same_thread[i] = known ? (static_cast<uint32_t>(event >> 8) == tid ? '1' : '0') : '?';
        }
    }
    trace_state.store(2, std::memory_order_release);
}

bool open_join(uint64_t gen) noexcept {
    using namespace session_reset;
    if (!scope.session || gen > max_recorded_gen || gen != scope.session + 1 ||
        active_hotjoins.load(std::memory_order_acquire) != 1) return false;
    const auto event = history[gen % history_size].load(std::memory_order_acquire);
    const auto tid = static_cast<uint32_t>(event >> 8);
    return (event >> 40) == gen && (event & 255u) == static_cast<unsigned char>(Reset::hotjoin) &&
           tid && tid != GetCurrentThreadId();
}

// Validate only the current native input. B is the Save frame's inline output at S + 0x70.
bool fresh_input(Byte* input, uint64_t gen, const char*& reason) noexcept {
    if (scope.pack_gen != gen || !open_join(gen)) return false;
    reason = "layout";
    if (reinterpret_cast<uintptr_t>(input) + 0x70 != scope.out_id ||
        load<const Byte*>(input) != image + 0x4b31bc8 || load<uintptr_t>(input + 0x38) != scope.out_id ||
        load<uint16_t>(input + 0x54) || load<int32_t>(input + 0x4c)) return false;
    const auto b = load<save::Buffer>(input + 0x70);
    if (b.owner != reinterpret_cast<uintptr_t>(image + 0x5439dc0) || !b.data ||
        b.size <= 0 || b.size > b.capacity || b.data > UINTPTR_MAX - b.capacity) return false;
    reason = "other";
    return role() == 2 && open_join(gen) && session_reset::generation() == gen;
}

bool WINAPI on_zip(Byte* archive, Byte* input, const void* name, int method, int level) {
    const auto ret = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) - reinterpret_cast<uintptr_t>(image);
    // Avoid double-hooking 0x3ba8dd0 in V3_PROFILE: forward format 2/3 saves to stream_save.
    if (ret == 0x36868bdu) {
        return v3::stream_save::dispatch_zip(archive, input, name, method, level, orig_zip);
    }
    if (!zip_site(ret)) return orig_zip(archive, input, name, method, level);
    const auto r = role();
    const auto gen = session_reset::generation();
    const auto gate = scope.check(input, r, gen, method, level, archive && name);
    const auto serial = scope.serial;
    scope.serial = Serial::spent;
    const auto timed_zip = [&](int chosen, std::atomic<uint64_t>& elapsed) {
        const auto start = now_qpc();
        const bool ok = orig_zip(archive, input, name, method, chosen);
        const auto end = now_qpc();
        if (start && end > start) elapsed.fetch_add(end - start, std::memory_order_relaxed);
        zip_stage.record(start, end, ok);
        return ok;
    };
    const char* reason = serial == Serial::outside ? "no_h" :
                         serial == Serial::complete ? "other" : "no_output";
    if (gate == Gate::generation && serial == Serial::complete && archive && name && method == 8 && level == 9 &&
        fresh_input(input, gen, reason)) {
        // Never rebind the Save generation or enter the date, hash or key paths.
        Restore guard(scope);
        fresh.fetch_add(1, std::memory_order_relaxed);
        bypass.fetch_add(1, std::memory_order_relaxed);
        fast.fetch_add(1, std::memory_order_relaxed);
        return timed_zip(1, fast_qpc);
    }
    if (gate != Gate::accept) {
        if (gate == Gate::role) bad_role.fetch_add(1, std::memory_order_relaxed);
        if (gate == Gate::scope) bad_scope.fetch_add(1, std::memory_order_relaxed);
        if (gate == Gate::generation) {
            bad_gen.fetch_add(1, std::memory_order_relaxed);
            record_bad_gen(gen, r, method, level, archive && name && method == 8 && level == 9, reason);
        }
        if (gate == Gate::args) bad_args.fetch_add(1, std::memory_order_relaxed);
        return timed_zip(level, fallback_qpc);
    }
    Restore guard(scope);
    int32_t start_date;
    const bool dated = date(start_date);
    fast.fetch_add(1, std::memory_order_relaxed);
    const bool ok = timed_zip(1, fast_qpc);
    if (!ok || !dated || !observe(archive, input, guard.saved.session, start_date))
        bypass.fetch_add(1, std::memory_order_relaxed);
    return ok;
}
#endif
} // namespace

#ifdef V3_PROFILE
void on_serial(void* out, bool post, bool valid) noexcept {
    if (!scope.owner) return;
    const auto prev = scope.serial;
    scope.serial = Serial::spent;
    if (!valid || !out || scope.input || role() != 2) return;
    const auto gen = session_reset::generation();
    const auto id = reinterpret_cast<uintptr_t>(out);
    if (!post && prev == Serial::empty) {
        scope.serial = gen == scope.session && !session_reset::active_hotjoins.load(std::memory_order_acquire)
                           ? Serial::pending : Serial::outside;
        scope.out_id = id;
    } else if (post && scope.out_id == id && (prev == Serial::pending || prev == Serial::outside)) {
        scope.serial = prev == Serial::pending && open_join(gen) ? Serial::complete : Serial::outside;
    }
}

uint32_t deflate_size(const Byte* header, int32_t size, int32_t raw) noexcept {
    if (!header || size < 30 || raw <= 0 || load<uint32_t>(header) != 0x04034b50 ||
        load<uint16_t>(header + 6) != 0 || load<uint16_t>(header + 8) != 8 ||
        load<int32_t>(header + 22) != raw) return 0;
    // Only the first complete local member, before any central directory or trailing bytes.
    const int offset = 30 + load<uint16_t>(header + 26) + load<uint16_t>(header + 28);
    const auto packed = load<uint32_t>(header + 18);
    return offset < size && packed == static_cast<uint32_t>(size - offset) ? packed : 0;
}

const GenerationTrace* first_bad_gen() noexcept {
    return trace_state.load(std::memory_order_acquire) == 2 ? &trace : nullptr;
}

Stats stats() noexcept {
    return {fast.load(), misses.load(), hits.load(), bypass.load(),
            bad_role.load(), bad_scope.load(), bad_gen.load(), bad_args.load(),
            fast_qpc.load(), fallback_qpc.load(), zip_valid.load(), raw_bytes.load(), deflate_bytes.load(),
            bad_gen_args.load(), fresh.load(), save_stage.snapshot(), pack_stage.snapshot(), zip_stage.snapshot(), sha_stage.snapshot()};
}
#endif

bool combat_scope() noexcept {
    auto* f = Rebuild::current;
    return f && f->gen && f->gen == session_reset::generation() && role() == 2 &&
           on_command_thread(f->gen, GetCurrentThreadId());
}

void combat_stats(unsigned long long* out) noexcept {
    out[0] = combat_main.load(std::memory_order_relaxed);
    out[1] = combat_other.load(std::memory_order_relaxed);
    out[2] = combat_fallback.load(std::memory_order_relaxed);
    out[3] = combat_cold.load(std::memory_order_relaxed);
}

#ifdef V3_PROFILE
bool prepare(Byte* base) {
    if (!base || std::memcmp(base + 0x2de376b, "\xe8\x00\x01\x00\x00", 5) ||
        std::memcmp(base + zip_call, "\xe8\xf1\x52\xdc\x00", 5)) return false;
    for (const auto& h : hooks)
        if (std::memcmp(base + h.rva, h.bytes, 24)) return false;
    for (const auto& h : fresh_sites)
        if (std::memcmp(base + h.rva, h.bytes, 24)) return false;
    for (const auto& h : h_sites)
        if (std::memcmp(base + h.rva, h.bytes, 24)) return false;
    for (const auto& h : travel_sites)
        if (std::memcmp(base + h.rva, h.bytes, 24)) return false;
    const bool combat = mp_unlock::enabled(mp_unlock::kUnlockJoinCombat);
    if (combat && !combat_join::verified(base)) return false;
    image = base;
    void* const detours[] = {reinterpret_cast<void*>(on_save), reinterpret_cast<void*>(on_pack),
                             reinterpret_cast<void*>(on_zip),
                             reinterpret_cast<void*>(on_h_phase<0xf9cd2d, orig_rebuild, h_rebuild>),
                             reinterpret_cast<void*>(on_h_phase<0x2dddaa2, orig_local, h_local>),
                             reinterpret_cast<void*>(on_states)};
    void** const originals[] = {reinterpret_cast<void**>(&orig_save), reinterpret_cast<void**>(&orig_pack),
                                reinterpret_cast<void**>(&orig_zip),
                                reinterpret_cast<void**>(&orig_rebuild), reinterpret_cast<void**>(&orig_local),
                                reinterpret_cast<void**>(&orig_states)};
    static_assert(std::size(hooks) == std::size(detours) && std::size(hooks) == std::size(originals));
    auto rollback = [&](size_t count) {
        for (size_t i = 0; i < count; ++i) {
            MH_RemoveHook(base + hooks[i].rva);
            *originals[i] = nullptr;
        }
        return false;
    };
    for (size_t i = 0; i < std::size(hooks); ++i)
        if (MH_CreateHook(base + hooks[i].rva, detours[i], originals[i]) != MH_OK)
            return rollback(i);
    if (combat && !install_combat(base)) return rollback(std::size(hooks));
    hotjoin_clock = now_qpc;
    return true;
}
#else
bool prepare_rebuild(Byte* base) {
    if (!base || std::memcmp(base + rebuild_hook.rva, rebuild_hook.bytes, 24) ||
        std::memcmp(base + states_hook.rva, states_hook.bytes, 24) ||
        std::memcmp(base + rebuild_site.rva, rebuild_site.bytes, 24) ||
        !combat_join::verified(base)) return false;
    for (const auto& h : travel_sites)
        if (std::memcmp(base + h.rva, h.bytes, 24)) return false;
    image = base;
    if (MH_CreateHook(base + rebuild_hook.rva, reinterpret_cast<void*>(on_rebuild),
                      reinterpret_cast<void**>(&orig_rebuild)) != MH_OK) return false;
    if (MH_CreateHook(base + states_hook.rva, reinterpret_cast<void*>(on_states),
                      reinterpret_cast<void**>(&orig_states)) == MH_OK) {
        if (install_combat(base)) return true;
        MH_RemoveHook(base + states_hook.rva);
        orig_states = nullptr;
    }
    MH_RemoveHook(base + rebuild_hook.rva);
    orig_rebuild = nullptr;
    return false;
}
#endif
} // namespace v3::join_deflate
