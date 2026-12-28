#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <wincrypt.h>
#include <MinHook.h>
#include <atomic>
#include <array>
#include <cstdio>
#include <cstring>
#include <string>

#include "scope_type.hpp"
#include "scope_operators.hpp"
#include "../scheduling/features.hpp"

namespace v3::scope_type {
namespace {
using Evaluate = unsigned char (WINAPI*)(Byte*, Byte*, unsigned char);
Evaluate native_outer{};
Byte* image{};
alignas(64) Catalogue catalogue;

template<size_t N>
bool matches(const Byte* base, uintptr_t rva, const char (&bytes)[N]) noexcept {
    static_assert(N == 25);
    return std::memcmp(base + rva, bytes, N - 1) == 0;
}

// Compare a digest of the original function bodies before MinHook enables
// any detours. Include the error exits and instrumented paths even though
// these always fall back. Work runs once, never inside script evaluation.
bool verify_code(const Byte* base) {
    if (field<uint32_t>(base, 0x5c3cc00) != 0 ||
        !matches(base, 0x35bb480, "\x48\x8b\xc4\x48\x89\x58\x08\x48\x89\x70\x18\x48\x89\x78\x20\x55\x41\x56\x41\x57\x48\x8d\xa8\xf8") ||
        !matches(base, 0x35bc850, "\x4c\x8b\xdc\x49\x89\x5b\x08\x57\x48\x81\xec\xc0\x00\x00\x00\x48\x8b\x01\x48\x8b\xf9\x41\x0f\xb6") ||
        !matches(base, 0x35bc750, "\x40\x53\x48\x83\xec\x60\x48\x8b\x01\x48\x8b\xda\x48\x8d\x54\x24\x30\xff\x50\x50\x41\xb8\x10\x00") ||
        !matches(base, 0x359f5f0, "\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x20\x0f\xb7\x19\x48\x8b\xf9\xe8\x3b\x02\x00\x00\x48\x8d\x14")) return false;
    std::array<Byte, 16384> data;
    DWORD used = 0;
    auto add = [&](uint32_t rva, unsigned n) {
        if (n > data.size() - used) return false;
        std::memcpy(data.data() + used, base + rva, n);
        used += n;
        return true;
    };
    for (const auto& s : contract::code)
        if (!add(s.rva, s.size)) return false;
    for (const auto& g : contract::getters)
        if (!add(g.rva, 24)) return false;
    for (const auto& m : contract::constructors)
        if (!add(m.rva, m.length)) return false;
    for (const auto& r : contract::references)
        if (!add(r.validator, r.adjustment ? 50 : 51) || !add(r.resolver, 178)) return false;
    Byte digest[32];
    DWORD size = sizeof digest;
    return CryptHashCertificate2(L"SHA256", 0, nullptr, data.data(), used, digest, &size) &&
           size == sizeof contract::digest && !std::memcmp(digest, contract::digest, size);
}

inline const Byte* script_tls() noexcept {
    // Registry initialization uses the executable's TLS block (slot 0).
    const Byte** blocks = nullptr;
    asm volatile("movq %%gs:0x58, %0" : "=r"(blocks));
    return blocks ? blocks[0] : nullptr;
}

template<class T>
bool hook(uintptr_t rva, T wrapper, T& target) {
    return MH_CreateHook(image + rva, reinterpret_cast<void*>(wrapper),
                         reinterpret_cast<void**>(&target)) == MH_OK;
}

using CheckFlags = bool (WINAPI*)(Byte*, uint16_t, unsigned char, unsigned);
using CheckType = bool (WINAPI*)(Byte*, const Byte*);
using CheckObject = bool (WINAPI*)(const Byte*);
using Execute = void (WINAPI*)(Byte*);
CheckFlags native_flags{};
CheckType native_type{};
CheckObject native_object{};
Execute native_tick{};
Mode mode{};
Window window;
std::atomic<bool> recording{}, sealed{}, overflow{};
std::atomic<Hit> hit{};

struct Totals {
    uint64_t fallback{}, empty{}, typed{}, mismatch{}, groups{}, children{};
    uint64_t reused{};
};
struct alignas(64) Lane {
    std::atomic<unsigned> busy{};
    Totals counts;
};
constexpr unsigned lane_count = 256;
Lane lanes[lane_count];
std::atomic<unsigned> next_lane{};
struct Guard {
    Lane& lane;
    explicit Guard(Lane& l) : lane(l) { ++lane.busy; }
    ~Guard() { --lane.busy; }
};

// In check mode the original entry executes once. Observe its existing
// child calls. An inner script operation has a separate frame; a call from a
// different use site cannot consume the current frame's observation.
struct Frame {
    Byte* trigger;
    Byte* context;
    Chosen chosen;
    Observation proof{};
    Logic op = Logic::other;
    First plan{};
    Chosen planned_child{};
    int32_t visited{};

    bool stable() const noexcept {
        return field<const Byte*>(trigger) == chosen.methods &&
               field<const Byte*>(context) == chosen.scope &&
               field<uint16_t>(chosen.scope) == chosen.kind &&
               (!chosen.kind || field<uint32_t>(chosen.scope, 8) == chosen.reference) &&
               field<Invoke>(chosen.methods, 0xc0) == chosen.callback;
    }
};
thread_local Frame* current{};
struct Bind {
    Frame* saved = current;
    explicit Bind(Frame* f) noexcept { current = f; }
    ~Bind() { current = saved; }
};

bool WINAPI check_flags(Byte* trigger, uint16_t kind, unsigned char bits, unsigned op) {
    auto* f = current;
    const bool ok = native_flags(trigger, kind, bits, op);
    if (f && __builtin_return_address(0) == image + 0x35bb521)
        f->proof.observe(Observation::flags, ok && trigger == f->trigger && op == 1 &&
                         kind == f->chosen.kind && (bits & 1));
    return ok;
}
bool WINAPI check_type(Byte* trigger, const Byte* scope) {
    auto* f = current;
    const bool ok = native_type(trigger, scope);
    if (f && __builtin_return_address(0) == image + 0x35bb534)
        f->proof.observe(Observation::type, ok && trigger == f->trigger &&
                         scope == f->chosen.scope && f->stable());
    return ok;
}
bool WINAPI check_object(const Byte* scope) {
    auto* f = current;
    const bool ok = native_object(scope);
    if (f && __builtin_return_address(0) == image + 0x35bb65d)
        f->proof.observe(Observation::validity, ok && scope == f->chosen.scope && f->stable());
    return ok;
}

// A separate frame is needed for direct and tail calls to the logical
// predicates that never visited the outer scope entry for their parent.
template<Logic op> Invoke original_operator{};

struct AuditWalk {
    Walk walk;
    Totals& totals;
    Frame* parent{};
};
thread_local AuditWalk* active_walk{};
struct BindWalk {
    AuditWalk* saved = active_walk;
    explicit BindWalk(AuditWalk* value) noexcept { active_walk = value; }
    ~BindWalk() { active_walk = saved; }
};

unsigned lane_for_thread() {
    static thread_local const unsigned index = next_lane.fetch_add(1);
    return index;
}

template<Logic op>
Byte WINAPI audit_operator(Byte* parent, Byte* context) {
    BindWalk hide(nullptr);
    Bind outer(nullptr);
    if (!recording.load()) return original_operator<op>(parent, context);
    const auto list = operands(image, parent, context);
    if (!list.data) return original_operator<op>(parent, context);
    const auto index = lane_for_thread();
    if (index >= lane_count) {
        overflow.store(true);
        return original_operator<op>(parent, context);
    }
    Guard guard(lanes[index]);
    if (!recording.load()) return original_operator<op>(parent, context);
    auto& c = guard.lane.counts;
    AuditWalk audit{{list, context, op}, c};
    auto* f = outer.saved;
    if (f && f->plan.child && f->trigger == parent && f->context == context && f->op == op) {
        if (f->visited++ || !f->proof.complete(f->chosen.kind) || !f->stable() ||
            list.data != f->plan.list || list.count != f->plan.count) ++c.mismatch;
        audit.parent = f;
    }
    BindWalk bind(&audit);
    const auto returned = original_operator<op>(parent, context);
    ++c.groups;
    c.children += audit.walk.visits;
    if (!audit.walk.complete(returned)) ++c.mismatch;
    return returned;
}

Byte WINAPI check(Byte* trigger, Byte* context, Byte quiet) {
    Bind hide(nullptr);
    BindWalk outer(nullptr);
    auto* audit = outer.saved;
    if (!audit) return native_outer(trigger, context, quiet);
    auto& c = audit->totals;
    auto& walk = audit->walk;
    const auto* reuse = walk.visits == 0 ? audit->parent : nullptr;
    const auto site = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) -
                      reinterpret_cast<uintptr_t>(image);
    walk.before(trigger, context, quiet, site);
    Chosen q;
    if (!eligible(catalogue, image, trigger, context, quiet, script_tls, q)) {
        if (reuse) ++c.mismatch;
        ++c.fallback;
        const auto returned = native_outer(trigger, context, quiet);
        walk.after(returned);
        return returned;
    }
    Frame frame{trigger, context, q};
    if (reuse) {
        if (reuse->plan.child != trigger || reuse->planned_child != q) ++c.mismatch;
        else ++c.reused;
    }
    frame.op = logic(image, q.callback);
    first_in_group(catalogue, image, q, trigger, context, frame.op, frame.plan, frame.planned_child);
    Bind bind(&frame);
    const auto returned = native_outer(trigger, context, quiet);
    if (frame.plan.child && frame.visited != 1) ++c.mismatch;
    walk.after(returned);
    if (q.code) ++c.typed;
    else ++c.empty;
    if (!frame.proof.complete(q.kind)) ++c.mismatch;
    return returned;
}

template<Logic op>
Byte WINAPI fast_operator(Byte* parent, Byte* context) {
    if (!active(hit.load(std::memory_order_relaxed)))
        return original_operator<op>(parent, context);
    return run_chain<op>(catalogue, image, parent, context,
                         []() noexcept { return script_tls(); },
                         [] { capture(hit); }, native_outer, original_operator<op>,
                         [](const Byte* base, Invoke fn) noexcept { return logic(base, fn); });
}

bool install_operators(bool audit) {
    // The combined digest includes all 111 bytes of each predicate. Their
    // initial 24 bytes are identical and do not identify the short circuit.
    if (!audit) native_outer = reinterpret_cast<Evaluate>(image + 0x35bb480);
    return hook(0x35bd350, audit ? audit_operator<Logic::all> : fast_operator<Logic::all>,
                original_operator<Logic::all>) &&
           hook(0x35c9540, audit ? audit_operator<Logic::any> : fast_operator<Logic::any>,
                original_operator<Logic::any>) &&
           hook(0x35c9980, audit ? audit_operator<Logic::none> : fast_operator<Logic::none>,
                original_operator<Logic::none>);
}

// Verification and timing use the same half-open window. One marker per
// timed run proves a real hit during measurement without per-call accounting.
void WINAPI tick(Byte* self) {
    if (!window.closed && !window.invalid) {
        const auto* app = field<const Byte*>(image, 0x5c70d70);
        const auto* logic = app ? field<const Byte*>(app, 0x608) : nullptr;
        const auto before = window.ticks;
        if (logic) window.visit_entry(field<int32_t>(logic, 8));
        else if (before) window.invalid = true;
        if (mode == Mode::check)
            recording.store(window.ticks && !window.invalid && !window.closed);
        else window.update_fast(hit, before);
        if (window.closed && !window.invalid) {
            sealed.store(true, std::memory_order_release);
        }
    }
    native_tick(self);
}

} // namespace

bool prepare(Byte* base, uint64_t mode_bits, bool record) {
    // No scope hooks in normal play or the benchmark control.
    if (!record) return true;
    wchar_t name[8]{}, hours[24]{};
    mode = parse(name, GetEnvironmentVariableW(L"V3PERF_SCOPE_TEST", name, 8));
    if (mode == Mode::off) return true;
    const auto n = GetEnvironmentVariableW(L"V3PERF_SCOPE_WINDOW", hours, 24);
    if (mode == Mode::invalid || mode_bits != feature::player ||
        !n || n >= 24 || !read_window(hours, window)) return false;
    if (!base || !verify_code(base) || !catalogue.init(base)) return false;
    image = base;
    if (!matches(base, 0xcb3dd0, "\x40\x55\x53\x56\x57\x41\x54\x41\x56\x41\x57\x48\x8d\x6c\x24\xd9\x48\x81\xec\xf0\x00\x00\x00\x83") ||
        !hook(0xcb3dd0, tick, native_tick)) return false;
    if (!install_operators(mode == Mode::check)) return false;
    if (mode == Mode::fast) return true;
    return hook(0x35bb480, check, native_outer) &&
           hook(0x35bc850, check_flags, native_flags) &&
           hook(0x35bc750, check_type, native_type) &&
           hook(0x359f5f0, check_object, native_object);
}

extern "C" __declspec(dllexport) void WINAPI V3FlushScopeType(const wchar_t* path) {
    static bool saved{};
    if (!path || !*path || saved || !image || !sealed.load(std::memory_order_acquire)) return;
    Totals c{};
    if (mode == Mode::check) {
        for (auto& lane : lanes) {
            if (lane.busy.load()) return;
            c.fallback += lane.counts.fallback;
            c.empty += lane.counts.empty;
            c.typed += lane.counts.typed;
            c.mismatch += lane.counts.mismatch;
            c.groups += lane.counts.groups;
            c.children += lane.counts.children;
            c.reused += lane.counts.reused;
        }
    }
    // Only a parent with an empty mask can lend a check. At least one
    // outer operator and its first fully checked child must exist.
    if (mode == Mode::check && (!c.reused || c.reused > c.empty || c.reused >= c.groups ||
        c.reused >= c.empty + c.typed || c.children != c.fallback + c.typed + c.empty)) return;
    auto file = std::wstring(path);
    file = file.substr(0, file.find_last_of(L"/\\") + 1) + L"scope_chains.csv";
    if (auto* f = _wfopen(file.c_str(), L"w")) {
        const int n = std::fprintf(f, "groups,children,reused\n%llu,%llu,%llu\n", c.groups, c.children,
                                   mode == Mode::check ? c.reused : uint64_t(window.applied));
        if (std::fclose(f) || n <= 0) return;
    } else return;
    const auto tmp = std::wstring(path) + L".tmp";
    if (auto* f = _wfopen(tmp.c_str(), L"w")) {
        const int n = std::fprintf(f, "mode,applied,start_hour,end_hour,entry_start,entry_stop,ticks,calls,fallback,empty,typed,mismatch,overflow\n"
                                     "%s,%u,%d,%d,%d,%d,%d,%llu,%llu,%llu,%llu,%llu,%u\n",
                                   mode == Mode::fast ? "fast" : "check", window.applied ? 1u : 0u,
                                   window.start, window.end, window.entry_start, window.entry_stop,
                                   window.ticks, c.fallback + c.empty + c.typed,
                                   c.fallback, c.empty, c.typed, c.mismatch,
                                   (overflow.load() || next_lane.load() > lane_count) ? 1u : 0u);
        if (!std::fclose(f) && n > 0 && MoveFileExW(tmp.c_str(), path, MOVEFILE_REPLACE_EXISTING))
            saved = true;
    }
}
} // namespace v3::scope_type
