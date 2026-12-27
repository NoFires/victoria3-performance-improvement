// Opt-in single-player index for the 1.15.3 nested 604D command.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstring>
#include <memory>
#include <new>
#include "command_ids.hpp"
#include "../scheduling/features.hpp"

namespace v3::ai::command_ids {
namespace {
using Byte = unsigned char;
using U64 = unsigned long long;
using Original = void (WINAPI*)(Byte*, Byte*);
struct Context { Byte* country; Word modifier; };
static_assert(sizeof(Pair) == 16 && sizeof(Context) == 16);

Byte* image = nullptr;
Original original = nullptr;
std::atomic<U64> fast{}, fallback{}, indexed_items{}, duplicates{};
constexpr auto relaxed = std::memory_order_relaxed;
bool indexing = false, auditing = false;
Audit audit;  // Single writer protected by the workspace lease.
std::atomic<U64> snapshot[5]{}, rejected{};
std::atomic<unsigned> sequence{};
// Allocate once during opt-in preparation, never on the command path.
std::unique_ptr<Workspace> workspace;

template<class T>
T load(const Byte* addr) noexcept {
    T value;
    std::memcpy(&value, addr, sizeof(value));
    return value;
}

template<class Fn>
Fn engine(unsigned rva) noexcept { return reinterpret_cast<Fn>(image + rva); }

// Only enter the verified regular path for a fresh output vector.
bool calculate(Byte* self, Byte* out, int count) {
    const int capacity = load<int>(out + 8);
    if (!eligible(count, self[0x54], load<int>(out + 12), capacity)) return false;
    auto* items = load<Byte*>(self + 0x10);
    if (!items || !inline_output(out, load<Byte*>(out), load<Byte*>(out + 0x10), capacity))
        return false;
    Byte* app = load<Byte*>(image + 0x5c70d70);
    Byte* flags = app ? load<Byte*>(app + 0x670) : nullptr;
    if (!flags || (*flags & 2)) return false;
    auto key = load<std::uint32_t>(self + 0x50);
    Byte* country = engine<Byte* (*)(std::uint32_t*)>(0x735ba0)(&key);
    using Valid = bool (*)(Byte*);
    Byte* vtable = country ? load<Byte*>(country + 0x10) : nullptr;
    Valid valid = vtable ? load<Valid>(vtable + 8) : nullptr;
    if (!valid || !valid(country + 0x10)) return false;
    auto* modifiers = load<Byte*>(country + 0xa28);
    if (!modifiers) return false;

    // No fallback past this point. Keep the game's budget, callbacks,
    // output allocation and append order. Replace only the list of IDs.
    Word a, b;
    auto* lhs = engine<Word* (*)(Word*, Byte*)>(0xd4d330)(&a, country);
    auto* rhs = engine<Word* (*)(Word*, Byte*, void*)>(0xd4d5c0)(&b, country, nullptr);
    const Word remaining = subtract(*lhs, *rhs);
    Context context{country, 0};
    engine<Word* (*)(Byte*, Word*, std::uint16_t)>(0x850830)(
        modifiers + 0x10, &context.modifier, load<std::uint16_t>(image + 0x543a294));

    const auto repeated = process(workspace->seen, count, remaining,
        [items](int i) { return load<Byte*>(items + i * sizeof(Byte*)); },
        [](Byte* item) { return load<std::uint32_t>(item + 8); },
        [&context](Byte* item, Word left) {
            const Word amount = load<Word>(item + 0x48);
            Word x, y;
            engine<Word* (*)(Byte*, Word*)>(0xd4acf0)(item, &x);
            engine<Word* (*)(Context*, Word*, Byte*)>(0xd4cdd0)(&context, &y, item);
            Pair tmp;
            using Evaluate = Pair* (*)(Pair*, Word, Word, Word, Word);
            return *engine<Evaluate>(0x8c3fe0)(&tmp, y, amount, left, x);
        },
        [out](Pair value) {
            engine<Pair* (*)(Byte*, Pair*)>(0x7c5bf0)(out, &value);
        });
    // A fresh output has one pair per ID actually probed, including repeats.
    indexed_items.fetch_add(load<int>(out + 12), relaxed);
    duplicates.fetch_add(repeated, relaxed);
    fast.fetch_add(1, relaxed);
    return true;
}

void observe(Byte* out, int count) {
    const auto size = load<int>(out + 12);
    auto* data = load<Byte*>(out);
    if ((size && !data) || !audit.observe(count, size, load<int>(out + 8),
            [data](int i) { return load<Pair>(data + i * sizeof(Pair)); })) {
        rejected.fetch_add(1, relaxed);
        return;
    }
    // Publish the completed fingerprint together, outside the per-item loop.
    sequence.fetch_add(1);
    snapshot[0] = audit.calls;
    snapshot[1] = audit.inputs;
    snapshot[2] = audit.outputs;
    snapshot[3] = audit.shape;
    snapshot[4] = audit.values;
    sequence.fetch_add(1);
}

void WINAPI collect(Byte* self, Byte* out) {
    if (!in_command || __builtin_return_address(0) != image + 0xd4e9e9 ||
        __atomic_load_n(image + 0x5c9d578, __ATOMIC_RELAXED) != 0)
        return original(self, out);

    Lease lease(*workspace);
    if (!lease.acquired || !self || !out) {
        if (auditing) rejected.fetch_add(1, relaxed);
        if (indexing) fallback.fetch_add(1, relaxed);
        return original(self, out);
    }
    const int count = load<int>(self + 0x1c);
    if (!indexing || !calculate(self, out, count)) {
        if (indexing) fallback.fetch_add(1, relaxed);
        original(self, out);
    }
    if (auditing) observe(out, count);
}
}  // namespace

bool prepare(Byte* base, std::uint64_t mode, bool record) {
    if (!record && (mode & feature::command_id_index)) return false;
    indexing = (mode & feature::command_id_index) != 0;
    char flag[2]{};
    auditing = record && (mode & ~feature::command_id_index) == feature::player &&
               GetEnvironmentVariableA("V3PERF_COMMAND_AUDIT", flag, 2) == 1 && flag[0] == '1';
    if (!indexing && !auditing) return true;
    // Entry, caller, original search loop and each direct engine dependency.
    const auto matches = [base](unsigned rva, const char (&bytes)[25]) {
        return std::memcmp(base + rva, bytes, 24) == 0;
    };
    if (!matches(0xd4e120, "\x48\x8b\xc4\x48\x89\x58\x10\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\x68\xb8\x48\x81") ||
        !matches(0xd4e9d1, "\x48\x8d\x4c\x24\x40\xe8\xb5\x17\x03\x00\x90\x48\x8d\x54\x24\x40\x49\x8b\xce\xe8\x37\xf7\xff\xff") ||
        !matches(0xd80210, "\x4c\x3b\xc8\x75\x10\x48\x8d\x47\x08\xc7\x43\x08\x0d\x00\x00\x00\x48\x89\x03\xeb\x0d\x4c\x8d\x43") ||
        !matches(0xd4e9e4, "\xe8\x37\xf7\xff\xff\x45\x33\xe4\x44\x89\x64\x24\x20\x44\x39\x64\x24\x4c\x0f\x8e\xcc\x02\x00\x00") ||
        !matches(0xd4e3e0, "\x39\x13\x0f\x84\xed\x00\x00\x00\xff\xc0\x48\x83\xc3\x04\x3b\xc1\x7c\xee\x89\x55\x50\x48\x8d\x55") ||
        !matches(0x735ba0, "\x48\x83\xec\x58\x48\x8b\x05\x75\x86\x50\x05\x8b\x11\x48\x85\xc0\x75\x67\x83\xfa\xff\x0f\x84\x8b") ||
        !matches(0xd4d330, "\x48\x89\x5c\x24\x08\x4c\x89\x44\x24\x18\x55\x56\x57\x48\x83\xec\x20\x48\x8b\xea\x48\x8b\xf1\x48") ||
        !matches(0xd4d5c0, "\x48\x89\x5c\x24\x20\x4c\x89\x44\x24\x18\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57\x48\x8d\xac") ||
        !matches(0x850830, "\x48\x89\x5c\x24\x08\x48\x89\x7c\x24\x10\x4c\x8b\x59\x08\x4c\x8b\xd1\x48\x63\x59\x14\x48\x8b\xfa") ||
        !matches(0xd4acf0, "\x48\x89\x5c\x24\x10\x48\x89\x6c\x24\x18\x56\x57\x41\x56\x48\x83\xec\x20\x48\x8b\xf9\x48\x8b\xf2") ||
        !matches(0xd4cdd0, "\x48\x89\x5c\x24\x18\x55\x56\x57\x41\x56\x41\x57\x48\x83\xec\x20\x4d\x8b\x48\x40\xbd\xff\xff\x00") ||
        !matches(0x8c3fe0, "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x48\x89\x7c\x24\x18\x48\x8b\x5c\x24\x28\x49\x3b\xd1\x48") ||
        !matches(0x7c5bf0, "\x48\x89\x5c\x24\x18\x57\x48\x83\xec\x20\x48\x8b\xd9\x48\x8b\xfa\x8b\x49\x08\x48\x63\x43\x0c\x3b")) return false;

    workspace.reset(new (std::nothrow) Workspace);
    if (!workspace) return false;
    image = base;
    active = MH_CreateHook(base + 0xd4e120, reinterpret_cast<void*>(collect),
                           reinterpret_cast<void**>(&original)) == MH_OK;
    return active;
}

// Keep V3ExtraStats and the standard 75-column benchmark trace unchanged.
extern "C" __declspec(dllexport) void WINAPI V3CommandIdStats(U64* out) {
    out[0] = fast.load(relaxed);
    out[1] = fallback.load(relaxed);
    out[2] = indexed_items.load(relaxed);
    out[3] = duplicates.load(relaxed);
}

extern "C" __declspec(dllexport) BOOL WINAPI V3CommandIdAudit(U64* out) {
    if (!auditing) return FALSE;
    // Only the sampler retries. The command thread never waits.
    for (unsigned attempt = 0; attempt < 16; ++attempt) {
        const auto version = sequence.load();
        if (version & 1u) continue;
        for (unsigned i = 0; i < 5; ++i) out[i] = snapshot[i].load();
        if (sequence.load() == version) {
            out[5] = rejected.load(relaxed);
            return TRUE;
        }
    }
    // A stalled writer must never stall shutdown or produce accepted evidence.
    out[5] = rejected.fetch_add(1, relaxed) + 1;
    return TRUE;
}
}  // namespace v3::ai::command_ids
