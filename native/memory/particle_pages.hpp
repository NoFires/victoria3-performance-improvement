#pragma once

#include <windows.h>
#include <bit>
#include <cstdint>
#include <cstring>
#include <new>

namespace v3::particle {

void prepare(unsigned char* base) noexcept;
void activate() noexcept;

// After construction only the header varies. Keep it within one private
// page, even when successive nodes start at different offsets in a page.
template<unsigned size_> class Pages {
    static_assert(size_ == 0x4060 || size_ == 0x8050);
    static constexpr unsigned page = 4096;
    static constexpr unsigned slots = 64;
    static constexpr unsigned prefix = size_ == 0x4060 ? 0x58 : 0x40;
    static constexpr unsigned stride_ = (size_ + 127) & ~127u;
    static constexpr unsigned bytes = page + slots * stride_;
    static_assert(prefix <= 128 && bytes % page == 0);
    struct Group {
        Group* next;
        std::uint64_t used;
    };
    SRWLOCK lock_ = SRWLOCK_INIT;
    HANDLE section_ = nullptr;
    Group* first_ = nullptr;

    bool seed(const unsigned char* src) noexcept {
        static constexpr unsigned char zeros[0x3060]{};
        constexpr bool emitter = size_ == 0x8050;
        if (std::memcmp(src + page, zeros, (emitter ? 0x4000 : size_) - page) ||
            (emitter && std::memcmp(src + 0x5000, zeros, size_ - 0x5000))) return false;
        section_ = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, bytes, nullptr);
        if (!section_) return false;
        auto* view = static_cast<unsigned char*>(MapViewOfFile(section_, FILE_MAP_WRITE, 0, 0, bytes));
        if (!view) return false;
        for (unsigned off = page; off < bytes; off += stride_)
            std::memcpy(view + off + prefix, src + prefix, size_ - prefix);
        UnmapViewOfFile(view);
        return true;
    }

    Group* map() noexcept {
        auto* view = static_cast<unsigned char*>(MapViewOfFile(section_, FILE_MAP_READ, 0, 0, bytes));
        if (!view) return nullptr;
        // FILE_MAP_COPY would charge commit for the entire view.
        DWORD old;
        bool ok = VirtualProtect(view, page, PAGE_WRITECOPY, &old);
        for (unsigned off = page; ok && off < bytes; off += stride_)
            ok = VirtualProtect(view + (off & ~(page - 1)), page, PAGE_WRITECOPY, &old);
        if (!ok) {
            UnmapViewOfFile(view);
            return nullptr;
        }
        return new(view) Group{first_, 0};
    }

    void close_empty() noexcept {
        if (!first_ && section_) {
            CloseHandle(section_);
            section_ = nullptr;
        }
    }

    bool locate(const void* p, bool release) noexcept {
        auto** link = &first_;
        while (auto* group = *link) {
            const auto off = reinterpret_cast<std::uintptr_t>(p) -
                             reinterpret_cast<std::uintptr_t>(group) - page;
            if (off < slots * stride_ && off % stride_ == 0) {
                const auto bit = std::uint64_t{1} << (off / stride_);
                if (!(group->used & bit)) return false;
                if (release && !(group->used &= ~bit)) {
                    *link = group->next;
                    UnmapViewOfFile(group);
                    close_empty();
                }
                return true;
            }
            link = &group->next;
        }
        return false;
    }

public:
    constexpr Pages() = default;
    Pages(const Pages&) = delete;
    Pages& operator=(const Pages&) = delete;

    unsigned char* copy(const unsigned char* src) noexcept {
        if (!src) return nullptr;
        AcquireSRWLockExclusive(&lock_);
        // The first slot retains the immutable table even while unoccupied.
        if (first_ ? std::memcmp(reinterpret_cast<const unsigned char*>(first_) + page + prefix,
                                 src + prefix, size_ - prefix) != 0 : !seed(src)) {
            close_empty();
            ReleaseSRWLockExclusive(&lock_);
            return nullptr;
        }
        Group* g = first_;
        while (g && g->used == UINT64_MAX) g = g->next;
        if (!g) {
            g = map();
            if (!g) {
                close_empty();
                ReleaseSRWLockExclusive(&lock_);
                return nullptr;
            }
            first_ = g;
        }
        const unsigned i = std::countr_zero(~g->used);
        g->used |= std::uint64_t{1} << i;
        ReleaseSRWLockExclusive(&lock_);
        auto* dst = reinterpret_cast<unsigned char*>(g) + page + i * stride_;
        std::memcpy(dst, src, prefix);
        return dst;
    }

    bool owns(const void* p) noexcept {
        AcquireSRWLockShared(&lock_);
        const bool owned = locate(p, false);
        ReleaseSRWLockShared(&lock_);
        return owned;
    }
    void release(void* p) noexcept {
        AcquireSRWLockExclusive(&lock_);
        locate(p, true);
        ReleaseSRWLockExclusive(&lock_);
    }
};

} // namespace v3::particle
