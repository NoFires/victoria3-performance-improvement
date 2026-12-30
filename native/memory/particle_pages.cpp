#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include "particle_pages.hpp"

namespace v3::particle {
namespace {
using Byte = unsigned char;
using Factory = Byte* (WINAPI*)(void*, const void*);
using Clone = Byte* (WINAPI*)(const Byte*);
using Destroy = Byte* (WINAPI*)(Byte*, unsigned);
std::atomic<bool> ready{false};
Byte* image;

template<unsigned Size, unsigned Vtable> struct Node {
    static inline Pages<Size> pages;
    static inline Factory factory;
    static inline Clone clone;
    static inline Destroy destroy;

    // Both creators return a fresh, unpublished node. Preserve the native
    // deep copy and transfer only the ownership of its strings or vector.
    static Byte* adopt(Byte* node) {
        if (!node || !ready.load(std::memory_order_acquire) ||
            *reinterpret_cast<Byte**>(node) != image + Vtable) return node;
        auto* dst = pages.copy(node);
        if (!dst) return node;
        if constexpr (Size == 0x4060) {
            // Two moved-from MSVC strings with inline storage.
            std::memset(node + 0x18, 0, 64);
            node[0x30] = node[0x50] = 15;
        } else {
            // Clear data, capacity and count. Leave the allocator intact.
            std::memset(node + 0x10, 0, 16);
        }
        destroy(node, 1);
        return dst;
    }
    static Byte* WINAPI create(void* self, const void* reg) {
        return adopt(factory(self, reg));
    }
    static Byte* WINAPI duplicate(const Byte* src) {
        return adopt(clone(src));
    }
    static Byte* WINAPI retire(Byte* node, unsigned flags) {
        if (!(flags & 1) || !pages.owns(node)) return destroy(node, flags);
        auto* result = destroy(node, flags & ~1u);
        pages.release(node);
        return result;
    }
};

using UserData = Node<0x4060, 0x4b06b88>;
using Emitter = Node<0x8050, 0x4b08af8>;
bool installed;
} // namespace

void prepare(Byte* base) noexcept {
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    if (!base || info.dwPageSize != 4096) return;
    auto matches = [base]<size_t N>(unsigned rva, const char (&bytes)[N]) {
        return std::memcmp(base + rva, bytes, N - 1) == 0;
    };
    auto slot = [base](unsigned rva, unsigned target) {
        return *reinterpret_cast<Byte**>(base + rva) == base + target;
    };
    if (!slot(0x4b08dd0, 0x3bf0aa0) || !slot(0x4a8b9d0, 0x3536130) ||
        !slot(0x4b06b88, 0x3bbfa50) || !slot(0x4b06b88 + 48, 0x3bd1d50) ||
        !slot(0x4b08af8, 0x3bc9b30) || !slot(0x4b08af8 + 48, 0x3bd80c0) ||
        !matches(0x3bf0aa0, "\x48\x83\xec\x48\xb9\x60\x40\x00\x00\xe8\x92\xf8\x80\x00\x48\x85\xc0\x74\x13\x48\x89\x44\x24\x60\x48\x8b\xc8\xe8\x20\xf0\xfc\xff") ||
        !matches(0x3536130, "\x48\x83\xec\x48\xb9\x50\x80\x00\x00\xe8\x02\xa2\xec\x00\x48\x85\xc0\x74\x13\x48\x89\x44\x24\x60\x48\x8b\xc8\xe8\x30\x37\x69\x00") ||
        !matches(0x3bd1d50, "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x20\x57\x48\x83\xec\x40\x48\x8b\xf1\xb9\x60\x40\x00\x00\xe8\xd4\xe5\x82\x00") ||
        !matches(0x3bd80c0, "\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x40\x48\x8b\xf9\xb9\x50\x80\x00\x00\xe8\x69\x82\x82\x00\x48\x8b\xd8\x48\x85") ||
        !matches(0x3bbfa50, "\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x20\x48\x8b\xf9\x8b\xda\x48\x83\xc1\x38\xe8\x68\xff\xab\xfc") ||
        !matches(0x3bc9b30, "\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10\x57\x48\x83\xec\x20\x48\x83\x79\x10\x00\x8b\xf2\x48\x8b") ||
        !matches(0x3bbfa71, "\x48\x8d\x05\x38\xf5\xb2\x00\x48\x89\x07\xf6\xc3\x01\x74\x08\x48\x8b\xcf\xe8\xa8\x07\x84\x00\x48") ||
        !matches(0x3bc9b7e, "\x48\x8d\x05\x2b\x54\xb2\x00\x48\x89\x03\x40\xf6\xc6\x01\x74\x08\x48\x8b\xcb\xe8\x9a\x66\x83\x00"))
        return;
    image = base;
    Byte* hooked[6];
    unsigned count = 0;
    auto hook = [&](unsigned rva, auto fn, auto& orig) {
        if (MH_CreateHook(base + rva, reinterpret_cast<void*>(fn),
                          reinterpret_cast<void**>(&orig)) != MH_OK) return false;
        hooked[count++] = base + rva;
        return true;
    };
    installed = hook(0x3bbfa50, UserData::retire, UserData::destroy) &&
                hook(0x3bc9b30, Emitter::retire, Emitter::destroy) &&
                hook(0x3bf0aa0, UserData::create, UserData::factory) &&
                hook(0x3536130, Emitter::create, Emitter::factory) &&
                hook(0x3bd1d50, UserData::duplicate, UserData::clone) &&
                hook(0x3bd80c0, Emitter::duplicate, Emitter::clone);
    if (!installed)
        while (count) MH_RemoveHook(hooked[--count]);
}

// Never publish a mapped node during hook installation or rollback.
void activate() noexcept {
    ready.store(installed, std::memory_order_release);
}
} // namespace v3::particle
