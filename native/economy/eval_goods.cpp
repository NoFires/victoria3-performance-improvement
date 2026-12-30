#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstdio>
#include "eval_goods.hpp"
#include "invest_eval_fast.hpp"

namespace v3::eval_goods {
namespace {
Byte* image{};
void* (*original_estimate)(void*, const Byte*, void*);
std::atomic<unsigned long long> prepared[5]{};
std::atomic<bool> mismatch{};
Byte* (*original_prepare)(Byte*, const Byte*);

struct Native {
    Byte* (*building)(const Byte*, const Byte*);
    Byte* (*range)(Byte*, const uintptr_t*);
    Byte* (*copy)(Byte*, const Byte*);
    Byte* (*finish)(Byte*, Byte*, Byte*);
    void (*release)(Byte**);
    Byte* (*init)(Byte*);
    void (*append)(Byte*, int, const Byte* const*, int);
    void (*destroy)(Byte*);
    Byte* (*merge)(Byte*, const Byte*);
    const Byte* (*country)(const uint32_t*);
    Byte* (*generated)(Byte*, const Byte*, const Byte*);
    void (*destroy_source)(Byte*);

    bool exists(Byte* building_object) const {
        auto* self = building_object + 8;
        const auto* table = read<const Byte*>(self);
        return read<uint8_t (*)(Byte*)>(table + 8)(self) != 0;
    }
    void retain(Byte* owner) const {
        __atomic_fetch_add(reinterpret_cast<uint32_t*>(owner + 8), 1u, __ATOMIC_SEQ_CST);
    }
} native;

// Read an existing TLS slot only. A call to 0x7d0400 could initialize
// one, or emit another diagnostic before returning to the original.
const Byte* quiet_manager() noexcept {
    const Byte** slots;
    asm volatile("movq %%gs:0x58, %0" : "=r"(slots));
    const Byte* tls = slots ? slots[0] : nullptr;
    if (!tls || !tls[0x44] || !(tls[0x86b0] & 1)) return nullptr;
    const auto thread_epoch = read<int32_t>(tls + 0x40);
    for (auto offset : {0x5c3dfb0, 0x5cadc20})
        if (!initialized(read<int32_t>(image + offset), thread_epoch)) return nullptr;
    const auto i = read<uint32_t>(tls + 0x86f8);
    if (i >= 16) return nullptr;
    const auto* slot = image + 0x5461bf8 + i * 16;
    if (__atomic_load_n(slot + 8, __ATOMIC_ACQUIRE) != 1) return nullptr;
    const auto* manager = read<const Byte*>(slot);
    return manager && !read<uint32_t>(manager + 0xf08) ? manager : nullptr;
}

bool fixed_input(const Byte* args) noexcept {
    return __atomic_load_n(image + 0x5c3e6b0, __ATOMIC_ACQUIRE) == 1 &&
           read<uint32_t>(image + 0x54662c8) == 1 &&
           no_merge(args, read<const Byte*>(image + 0x5c3fa80), image + 0x46c68c8, image + 0x67bfd0);
}

thread_local Scope scope;
thread_local Scratch* active{};

bool multiplayer() noexcept {
    return __atomic_load_n(image + invest_eval_fast::kRvaMpFlag, __ATOMIC_ACQUIRE) != 0;
}

void* on_estimate(void* out, const Byte* args, void* breakdown) {
    const auto site = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) -
                      reinterpret_cast<uintptr_t>(image);
    if (!target(multiplayer(), scope.busy, site, out, args, breakdown) ||
        mismatch.load(std::memory_order_relaxed)) {
        // A nested estimate must never use the outer permit or its allocator.
        Scope::Guard block(scope, nullptr);
        return original_estimate(out, args, breakdown);
    }
    Scratch scratch;
    Scope::Guard outer(scope, args);
    struct Reset { ~Reset() { active = nullptr; } } reset;
    active = &scratch;
    return original_estimate(out, args, nullptr);
}

Byte* on_prepare(Byte* out, const Byte* args) {
    if (!scope.claim(args)) return original_prepare(out, args);
    const auto site = reinterpret_cast<uintptr_t>(__builtin_return_address(0)) -
                      reinterpret_cast<uintptr_t>(image);
    const auto* manager = eligible(multiplayer(), false, site, out, args) &&
                          fixed_input(args) ? quiet_manager() : nullptr;
    if (!manager || !active) {
        prepared[0].fetch_add(1, std::memory_order_relaxed);
        return original_prepare(out, args);
    }
    auto& scratch = *active;
    scratch.pool = image + 0x46adbb8;
    scratch.allocator = image + 0x5439dc0;
    scratch.amount_table = image + 0x46df9b0;
    scratch.list_table = image + 0x47ad828;
    if constexpr (mode == Mode::check) {
        auto* normal = original_prepare(out, args);
        alignas(16) Byte trial[0xc0]{};
        const auto path = construct(native, trial, args, manager, scratch);
        // An unverified result might alias the original. Quarantine it and
        // stop trials for the whole process rather than releasing its storage.
        if (normal != out || !equivalent(out, trial, &scratch, sizeof(trial)))
            mismatch.store(true, std::memory_order_relaxed);
        else native.destroy(trial);
        prepared[unsigned(path)].fetch_add(1, std::memory_order_relaxed);
        return normal;
    }
    const auto path = construct(native, out, args, manager, scratch);
    prepared[unsigned(path)].fetch_add(1, std::memory_order_relaxed);
    return out;
}

template<size_t N>
bool matches(const Byte* base, uintptr_t site, const char (&bytes)[N]) noexcept {
    static_assert(N == 25);
    return !std::memcmp(base + site, bytes, N - 1);
}

bool allocator_signatures(const Byte* base) noexcept {
    // Vtable entries are relocated pointers. Compare RVAs after relocation.
    for (auto table : {0x46df9b0, 0x47ad828}) {
        const auto* p = base + table;
        if (read<const Byte*>(p + 0x10) != base + 0x67efa0 ||
            read<const Byte*>(p + 0x20) != base + (table == 0x46df9b0 ? 0x681bc0 : 0x729700) ||
            read<const Byte*>(p + 0x38) != base + (table == 0x46df9b0 ? 0x681bd0 : 0x729710)) return false;
    }
    if (!matches(base, 0x67c36e, "\x48\x8d\x05\x4b\xda\xdb\x04\x48\x89\x43\x10\x48\x8b\xc3\x48\x83\xc4\x20\x5b\xc3\x48\x8d\x0d\x27") ||
        !matches(base, 0x67efa0, "\x40\x53\x48\x83\xec\x20\x48\x8d\x41\x08\x48\x8b\xda\x48\x3b\xd0\x74\x1b\x48\x8b\x01\xff\x50\x38") ||
        !matches(base, 0x681bc0, "\x48\x8d\x41\x08\x48\x89\x02\x41\xc7\x00\x80\x00\x00\x00\xc3\xcc\x48\x8b\x81\x08\x04\x00\x00\xc3") ||
        !matches(base, 0x681bd0, "\x48\x8b\x81\x08\x04\x00\x00\xc3\xcc\xcc\xcc\xcc\xcc\xcc\xcc\xcc\x48\x8d\x41\x08\x48\x89\x02\x41") ||
        !matches(base, 0x729700, "\x48\x8d\x41\x08\x48\x89\x02\x41\xc7\x00\x20\x00\x00\x00\xc3\xcc\x48\x8b\x81\x08\x01\x00\x00\xc3") ||
        !matches(base, 0x729710, "\x48\x8b\x81\x08\x01\x00\x00\xc3\xcc\xcc\xcc\xcc\xcc\xcc\xcc\xcc\x48\x83\xec\x28\x48\x83\x3d\xdc") ||
        !matches(base, 0x9e18cd, "\x48\x8d\x05\xdc\xe0\xcf\x03\x48\x89\x44\x24\x40\x48\x8d\x05\xe0\x84\xa5\x04\x48\x89\x84\x24\x48") ||
        !matches(base, 0x1833e24, "\x48\x8d\x05\xfd\x99\xf7\x02\x48\x89\x07\x48\x8d\x05\x8b\x5f\xc0\x03\x48\x89\x87\x08\x01\x00\x00") ||
        !matches(base, 0xc947e7, "\x4c\x8d\x25\xca\x93\xa1\x03\x4c\x89\x65\x80\x48\x8d\x4d\x88\xe8\x45\x7b\x9e\xff\xc5\xf9\xef\xc0") ||
        !matches(base, 0xc94839, "\x48\x8b\x1f\x48\x8b\x77\x08\x48\x3b\xde\x74\x35\x66\x66\x66\x0f\x1f\x84\x00\x00\x00\x00\x00\x48") ||
        !matches(base, 0xc94850, "\x48\x8b\x3b\x48\x8d\x97\x98\x00\x00\x00\x48\x8d\x4d\x80\xe8\xcd\x67\x7f\x00\x48\x8d\x57\x48\x48") ||
        !matches(base, 0xc9486c, "\xe8\xbf\x67\x7f\x00\x48\x83\xc3\x08\x48\x3b\xde\x75\xd6\x4c\x89\x65\xd0\xc5\xf9\xef\xc0\x33\xc0") ||
        !matches(base, 0xc94958, "\x4c\x8d\x45\xd0\x48\x8d\x55\x20\x49\x8b\xce\xe8\x78\xff\xfe\xff\x90\x48\x8b\x54\x24\x50\x48\x85") ||
        !matches(base, 0x148b030, "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x41\x56\x48\x83") ||
        !matches(base, 0xc86533, "\x48\x8b\x07\x8b\x88\xb0\x0e\x00\x00\x89\x8d\x18\x03\x00\x00\x48\x8d\x8d\x18\x03\x00\x00\xe8\x52") ||
        !matches(base, 0x735ba0, "\x48\x83\xec\x58\x48\x8b\x05\x75\x86\x50\x05\x8b\x11\x48\x85\xc0\x75\x67\x83\xfa\xff\x0f\x84\x8b") ||
        !matches(base, 0xc94720, "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x57\x48\x83\xec\x50\x83\x3d\x92\x11\x7d\x04\x00\x49\x8b") ||
        !matches(base, 0x864520, "\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x20\x48\x8b\xd9\x48\x8b\x91\xd0\x00\x00\x00\x33\xff\x48\x85") ||
        !matches(base, 0xc8659e, "\xe8\x7d\xdf\xbd\xff\x90\x48\x8b\x4f\x10\x48\x8b\x01\xff\x10\x84\xc0\x74\x34\x41\xb8\xa0\x86\x01") ||
        !matches(base, 0x149e1d5, "\x4b\x8b\x14\xc8\x48\x89\x44\x24\x40\x48\x89\x54\x24\x48\x48\x8d\x4c\x24\x50\xe8\x53\xe1\x1d\xff") ||
        !matches(base, 0x14c90ee, "\x48\x39\x01\x0f\x85\x8c\x00\x00\x00\x48\x63\x43\x24\x41\x3b\x41\x1c\x0f\x85\x7e\x00\x00\x00\x4c") ||
        !matches(base, 0xc8875d, "\xe8\x7e\xda\xff\xff\x48\x8b\x9c\x24\x40\x05\x00\x00\x48\x81\xc4\x00\x05\x00\x00\x41\x5f\x41\x5e") ||
        !matches(base, 0xc86250, "\x48\x8b\x4b\x68\x89\x7b\x64\x48\x8b\x01\xff\x50\x10\x48\x89\x7b\x58\x89\x7b\x60\x48\x8b\x53\x30") ||
        !matches(base, 0xc86281, "\x48\x8b\x53\x08\x48\x85\xd2\x74\x14\x48\x8b\x4b\x18\x89\x7b\x14\x48\x8b\x01\xff\x50\x10\x48\x89") ||
        !matches(base, 0xc8735f, "\x48\x8d\x95\xa0\x01\x00\x00\x48\x8d\x8d\x40\x01\x00\x00\xe8\xce\x42\xc9\xff\x90\x48\x8d\x95\xf0") ||
        !matches(base, 0x164de0e, "\x83\x7d\xac\x00\x7f\x31\x48\x8b\x85\x10\x25\x00\x00\x48\x89\x85\x98\x00\x00\x00\x48\x8d\x95\x98")) return false;
    return true;
}
} // namespace

bool prepare(Byte* base) {
    if constexpr (mode == Mode::off) return true;
    if (!base || !allocator_signatures(base) ||
        !matches(base, invest_eval_fast::kRvaParentFn, invest_eval_fast::kSigParentFn) ||
        !matches(base, 0x164de56, "\xe8\xb5\x88\x63\xff\x48\x8d\x95\x68\x01\x00\x00\x48\x8d\x8d\x50\x10\x00\x00\xe8\x42\x5e\x62\xff") ||
        !matches(base, 0xc86756, "\xe8\x15\xfd\xff\xff\x90\x49\x8b\x57\x08\x49\x8b\x0f\xe8\x18\x47\x15\x00\x4c\x8b\xe0\x48\x8b\x48") ||
        !matches(base, 0xc86470, "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x55\x48\x8d\xac\x24\x00\xfd\xff\xff") ||
        !matches(base, 0x796e50, "\x48\x8b\x05\x29\x8c\x4a\x05\xc3\xcc\xcc\xcc\xcc\xcc\xcc\xcc\xcc\x48\x89\x5c\x24\x08\x57\x48\x83") ||
        !matches(base, 0x732444, "\x48\x8d\x05\x7d\x44\xf9\x03\x48\x89\x03\x48\x8b\x43\x08\x48\x63\x48\x04\x48\x8d\x05\x9b\x88\xf8") ||
        !matches(base, 0x73249b, "\xc6\x05\x0e\xc2\x50\x05\x01\x48\x8b\x5c\x24\x68\x48\x83\xc4\x50\x5f\xc3\x48\x89\x7c\x24\x20\x45") ||
        !matches(base, 0x67bfd0, "\x32\xc0\xc3\xcc\xcc\xcc\xcc\xcc\xcc\xcc\xcc\xcc\xcc\xcc\xcc\xcc\x48\x83\xec\x48\x48\x8b\xca\xe8") ||
        !matches(base, 0xc865a4, "\x48\x8b\x4f\x10\x48\x8b\x01\xff\x10\x84\xc0\x74\x34\x41\xb8\xa0\x86\x01\x00\x48\x8b\x57\x10\x48") ||
        !matches(base, 0xddae80, "\x48\x89\x5c\x24\x10\x57\x48\x83\xec\x30\x83\x3d\x37\xaa\x68\x04\x00\x48\x8b\xda\x48\x8b\xf9\x75") ||
        !matches(base, 0xc947c0, "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x55\x57\x41\x54\x41\x56\x41\x57\x48\x8d\x6c\x24\x90\x48") ||
        !matches(base, 0xc862b0, "\x48\x89\x5c\x24\x10\x48\x89\x74\x24\x18\x48\x89\x4c\x24\x08\x57\x41\x56\x41\x57\x48\x83\xec\x20") ||
        !matches(base, 0x91b640, "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x57\x48\x83\xec\x20\x48\x8d\x05\x62\x25\xd9\x03\x48\x8b") ||
        !matches(base, 0xc848e0, "\x4c\x89\x44\x24\x18\x48\x89\x54\x24\x10\x48\x89\x4c\x24\x08\x55\x53\x56\x57\x41\x54\x41\x55\x41") ||
        !matches(base, 0xc8649c, "\xe8\xdf\x49\x15\x00\x48\x8b\xd8\x48\x8d\x48\x08\x48\x8b\x11\xff\x52\x08\x84\xc0\x74\x2c\x48\x8b") ||
        !matches(base, 0xc864d4, "\xe8\xe7\xe2\x00\x00\xe9\xc6\x00\x00\x00\x80\x7f\x40\x00\x74\x4f\x48\x8b\x57\x38\x48\x8d\x8d\xa0") ||
        !matches(base, 0xc864ef, "\xe8\xbc\xfd\xff\xff\x90\x48\x8d\x95\xa8\x00\x00\x00\x48\x8d\x4c\x24\x78\xe8\x3a\x51\xc9\xff\x48") ||
        !matches(base, 0xc86524, "\xe8\xb7\xe3\xff\xff\x90\x48\x8d\x8d\xa0\x00\x00\x00\xeb\x6b\x48\x8b\x07\x8b\x88\xb0\x0e\x00\x00") ||
        !matches(base, 0xc866df, "\xe8\xfc\xe1\xff\xff\x90\x48\x8d\x4d\xe0\xe8\xf2\xfa\xff\xff\x48\x8b\xc6\x4c\x8d\x9c\x24\x00\x04") ||
        !matches(base, 0x7d041c, "\x65\x48\x8b\x04\x25\x58\x00\x00\x00\x48\x8b\x18\x41\xbf\xb0\x86\x00\x00\x41\x8b\x04\x1f\x41\xbd") ||
        !matches(base, 0x7d0479, "\x8b\xc7\x48\x63\xff\x4c\x63\xf0\x4d\x03\xf6\x4c\x8d\x25\x55\x17\xc9\x04\x43\x80\x7c\xf4\x20\x00") ||
        !matches(base, 0x7d0540, "\x4a\x63\x04\x2b\x48\xc1\xe0\x04\x48\x83\xc0\x18\x49\x03\xc4\x80\x78\x08\x00\x74\x1d\x48\x8b\x5c") ||
        !matches(base, 0x9761c0, "\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x30\x48\x63\xfa\x48\x8b\xd9\x8b\x91\x08\x0f\x00\x00\x85\xd2") ||
        !matches(base, 0x798590, "\x40\x57\x48\x83\xec\x20\x48\x8b\x39\x48\x85\xff\x74\x42\xb8\xff\xff\xff\xff\xf0\x0f\xc1\x47\x08") ||
        !matches(base, 0x67c340, "\x40\x53\x48\x83\xec\x20\x33\xc0\x48\x8b\xd9\x48\x89\x01\x48\x89\x41\x08\x65\x48\x8b\x04\x25\x58") ||
        !matches(base, 0x9a85b0, "\x40\x53\x55\x56\x57\x48\x83\xec\x28\x48\x63\x41\x0c\x49\x8b\xd8\x44\x8b\x41\x08\x48\x8b\xf9\x49") ||
        !matches(base, 0xc861e0, "\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x20\x48\x8b\x91\xa0\x00\x00\x00\x33\xff\x48\x8b\xd9\x48\x85") ||
        !matches(base, 0x148abb0, "\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x30\xf3\x4c\x0f\xb8\x41\x20\xf3\x48\x0f\xb8\x41\x28\x48\x8b") ||
        !matches(base, 0x149e160, "\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x48\x89\x7c\x24\x20\x41\x56\x48\x83") ||
        !matches(base, 0x149e1c0, "\x49\x8b\x3e\x8b\xcb\xe8\x56\xb7\xfe\xff\x4c\x63\xcb\x49\x8b\x56\x08\x4c\x8b\x42\x08\x4b\x8b\x14") ||
        !matches(base, 0x1489920, "\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x40\x8b\xf9\xe8\xcf\x6a\x34\xff\x48\x8b\x18\x48\x85\xdb\x75") ||
        !matches(base, 0x9761f8, "\x85\xff\x78\x15\x3b\xbb\x8c\x00\x00\x00\x7d\x0d\x48\x8b\x83\x80\x00\x00\x00\x48\x8b\x1c\xf8\xeb") ||
        !matches(base, 0x14c9070, "\x48\x89\x5c\x24\x10\x4c\x89\x4c\x24\x20\x44\x89\x44\x24\x18\x55\x56\x57\x41\x54\x41\x55\x41\x56") ||
        !matches(base, 0x14c90e0, "\x48\x3b\x43\x08\x0f\x85\x9c\x00\x00\x00\x48\x8b\x43\x10\x48\x39\x01\x0f\x85\x8c\x00\x00\x00\x48") ||
        !matches(base, 0xabbef0, "\x40\x55\x41\x56\x48\x83\xec\x28\x48\x8b\xea\x4c\x8b\xf1\x48\x3b\xca\x0f\x84\xae\x00\x00\x00\x48") ||
        !matches(base, 0xabbf30, "\x48\x8b\x1f\x4c\x8b\xc7\x49\x8b\x06\x8b\x4b\x10\x3b\x48\x10\x7d\x13\x4c\x8b\xc6\x49\x8b\xd6\x49") ||
        !matches(base, 0xc849f1, "\x48\x8d\x54\x24\x30\x49\x8b\xcd\xe8\xb2\x61\x80\x00\x48\x8d\x54\x24\x30\x49\x8d\x4d\x50\xe8\xa4") ||
        !matches(base, 0xc84aba, "\x48\x83\xfb\x20\x7f\x0d\x49\x8b\xd7\x48\x8b\xcf\xe8\x25\x74\xe3\xff\xeb\x6a\x48\x8b\xc3\x48\x99") ||
        !matches(base, 0xc862ce, "\x48\x8b\x02\x48\x89\x01\x48\x85\xc0\x74\x04\xf0\xff\x40\x08\x48\x83\xc2\x08\x48\x83\xc1\x08\xe8") ||
        !matches(base, 0xc88756, "\x48\x8d\x8d\xa0\x01\x00\x00\xe8\x7e\xda\xff\xff\x48\x8b\x9c\x24\x40\x05\x00\x00\x48\x81\xc4\x00") ||
        !matches(base, 0x164de14, "\x48\x8b\x85\x10\x25\x00\x00\x48\x89\x85\x98\x00\x00\x00\x48\x8d\x95\x98\x00\x00\x00\x48\x8d\x8d") ||
        !matches(base, 0xc84910, "\x49\x8b\xf0\x4c\x8b\xf2\x4c\x8b\xe9\xe8\x22\x6d\xc9\xff\x90\x48\x8b\xd6\x49\x8d\x4d\x50\xe8\x15") ||
        !matches(base, 0xc84a0c, "\x8b\x5c\x24\x40\x41\x03\x5f\x0c\x41\x3b\x5f\x08\x7e\x24\x49\x8b\x4f\x10\x8b\xd3\x48\xc1\xe2\x03")) return false;
    image = base;
    native.building = reinterpret_cast<decltype(native.building)>(base + 0xddae80);
    native.range = reinterpret_cast<decltype(native.range)>(base + 0xc947c0);
    native.copy = reinterpret_cast<decltype(native.copy)>(base + 0x91b640);
    native.finish = reinterpret_cast<decltype(native.finish)>(base + 0xc848e0);
    native.release = reinterpret_cast<decltype(native.release)>(base + 0x798590);
    native.init = reinterpret_cast<decltype(native.init)>(base + 0x67c340);
    native.append = reinterpret_cast<decltype(native.append)>(base + 0x9a85b0);
    native.destroy = reinterpret_cast<decltype(native.destroy)>(base + 0xc861e0);
    native.merge = reinterpret_cast<decltype(native.merge)>(base + 0x148b030);
    native.country = reinterpret_cast<decltype(native.country)>(base + 0x735ba0);
    native.generated = reinterpret_cast<decltype(native.generated)>(base + 0xc94720);
    native.destroy_source = reinterpret_cast<decltype(native.destroy_source)>(base + 0x864520);
    // Registered with the rest of the core batch. A failure rolls back both.
    return MH_CreateHook(base + invest_eval_fast::kRvaParentFn, reinterpret_cast<void*>(on_estimate),
                         reinterpret_cast<void**>(&original_estimate)) == MH_OK &&
           MH_CreateHook(base + 0xc86470, reinterpret_cast<void*>(on_prepare),
                         reinterpret_cast<void**>(&original_prepare)) == MH_OK;
}

std::size_t summary(char* buf, std::size_t capacity) noexcept {
    if constexpr (mode == Mode::off) return 0;
    if (!image || !buf || !capacity) return 0;
    const int n = std::snprintf(buf, capacity,
        "[eval_goods] check=%u fallback=%llu existing=%llu supplied=%llu direct=%llu generated=%llu mismatch=%u\n",
        unsigned(mode == Mode::check), prepared[0].load(), prepared[1].load(), prepared[2].load(),
        prepared[3].load(), prepared[4].load(), unsigned(mismatch.load()));
    if (n < 0 || std::size_t(n) >= capacity) {
        buf[0] = 0;
        return 0;
    }
    return std::size_t(n);
}
} // namespace v3::eval_goods
