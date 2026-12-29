#include "runtime.hpp"
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <libkern/OSCacheControl.h>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <mach-o/nlist.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <pthread.h>
#include <string_view>
#include <unistd.h>
#include <unordered_map>
#include <vector>

namespace v3mac {
namespace {

template<class F>
void each_command(const std::uint8_t* header, F visit) {
    const auto* h = reinterpret_cast<const mach_header_64*>(header);
    auto* lc = reinterpret_cast<const load_command*>(h + 1);
    for (std::uint32_t i = 0; i < h->ncmds; ++i) {
        visit(lc);
        lc = reinterpret_cast<const load_command*>(reinterpret_cast<const char*>(lc) + lc->cmdsize);
    }
}

Image find_image() {
    Image out;
    for (std::uint32_t i = 0; i < _dyld_image_count(); ++i) {
        const auto* h = _dyld_get_image_header(i);
        if (h->filetype != MH_EXECUTE) continue;
        out.header = reinterpret_cast<const std::uint8_t*>(h);
        out.slide = _dyld_get_image_vmaddr_slide(i);
        each_command(out.header, [&](const load_command* lc) {
            if (lc->cmd != LC_SEGMENT_64) return;
            const auto* s = reinterpret_cast<const segment_command_64*>(lc);
            if (std::strcmp(s->segname, "__TEXT")) return;
            out.text_begin = s->vmaddr + out.slide;
            out.text_end = out.text_begin + s->vmsize;
        });
    }
    return out;
}

} // namespace

const Image& image() {
    static const Image value = find_image();
    return value;
}

bool uuid_matches() {
    bool ok = false;
    each_command(image().header, [&](const load_command* lc) {
        if (lc->cmd == LC_UUID)
            ok = !std::memcmp(reinterpret_cast<const uuid_command*>(lc)->uuid, kGameUuid, 16);
    });
    return ok;
}

bool resolve(const std::vector<Symbol>& wanted) {
    const symtab_command* table = nullptr;
    std::uintptr_t linkedit = 0;
    each_command(image().header, [&](const load_command* lc) {
        if (lc->cmd == LC_SYMTAB) table = reinterpret_cast<const symtab_command*>(lc);
        if (lc->cmd == LC_SEGMENT_64) {
            const auto* s = reinterpret_cast<const segment_command_64*>(lc);
            if (!std::strcmp(s->segname, "__LINKEDIT")) linkedit = s->vmaddr - s->fileoff + image().slide;
        }
    });
    if (!table || !linkedit) return false;
    std::unordered_multimap<std::string_view, void**> pending;
    for (const auto& w : wanted) {
        *w.out = nullptr;
        pending.emplace(w.mangled, w.out);
    }
    const auto* symbols = reinterpret_cast<const nlist_64*>(linkedit + table->symoff);
    const char* names = reinterpret_cast<const char*>(linkedit + table->stroff);
    for (std::uint32_t i = 0; i < table->nsyms && !pending.empty(); ++i) {
        if ((symbols[i].n_type & N_STAB) || (symbols[i].n_type & N_TYPE) != N_SECT) continue;
        const auto [first, last] = pending.equal_range(names + symbols[i].n_un.n_strx);
        for (auto hit = first; hit != last; ++hit)
            *hit->second = reinterpret_cast<void*>(symbols[i].n_value + image().slide);
        pending.erase(first, last);
    }
    for (const auto& [name, out] : pending) log("missing symbol %s", name.data());
    return pending.empty();
}

std::size_t relocate(const std::uint32_t* code, std::uintptr_t pc, std::uint32_t* out, std::size_t capacity) {
    std::size_t n = 0;
    const auto put = [&](std::uint32_t w) { if (n < capacity) out[n] = w; ++n; };
    // ldr x17, #8 ; b(l)r x17 ; .quad address  (x16/x17 are free at a function boundary)
    const auto jump = [&](std::uintptr_t to, bool link) {
        if (link) {
            put(0x58000071); put(0xd63f0220); put(0x14000003);  // ldr x17,#12 ; blr x17 ; b #12
        } else {
            put(0x58000051); put(0xd61f0220);                    // ldr x17,#8 ; br x17
        }
        put(static_cast<std::uint32_t>(to)); put(static_cast<std::uint32_t>(to >> 32));
    };
    const auto extend = [](std::uint32_t value, unsigned bits) {
        return static_cast<std::int64_t>(static_cast<std::uint64_t>(value) << (64 - bits)) >> (64 - bits);
    };
    const std::uintptr_t end = pc + 16;
    for (unsigned i = 0; i < 4; ++i, pc += 4) {
        const std::uint32_t w = code[i];
        const auto inside = [&](std::uintptr_t to) { return to >= end - 16 && to < end; };
        if ((w & 0x7c000000) == 0x14000000) {                    // b, bl
            const auto to = pc + extend(w & 0x3ffffff, 26) * 4;
            if (inside(to)) return 0;
            jump(to, w >> 31);
        } else if ((w & 0xff000010) == 0x54000000 || (w & 0x7e000000) == 0x34000000) {  // b.cond, cbz, cbnz
            const auto to = pc + extend(w >> 5 & 0x7ffff, 19) * 4;
            if (inside(to)) return 0;
            put((w & ~0x00ffffe0u) | (2u << 5)); put(0x14000005);   // taken: skip one ; else: over the jump
            jump(to, false);
        } else if ((w & 0x7e000000) == 0x36000000) {              // tbz, tbnz
            const auto to = pc + extend(w >> 5 & 0x3fff, 14) * 4;
            if (inside(to)) return 0;
            put((w & ~0x0007ffe0u) | (2u << 5)); put(0x14000005);
            jump(to, false);
        } else if ((w & 0x1f000000) == 0x10000000) {              // adr, adrp
            const auto imm = extend((w >> 5 & 0x7ffff) << 2 | (w >> 29 & 3), 21);
            if ((w & 30) == 16) return 0;
            const auto to = w >> 31 ? (pc & ~std::uintptr_t{0xfff}) + imm * 4096 : pc + imm;
            put(0x58000040 | (w & 31)); put(0x14000003);            // ldr xd,#8 ; b #12
            put(static_cast<std::uint32_t>(to)); put(static_cast<std::uint32_t>(to >> 32));
        } else if ((w & 0x3b000000) == 0x18000000) {              // literal loads: never at our entries
            return 0;
        } else if ((w & 0xff000010) == 0x54000010) {              // bc.cond
            return 0;
        } else {
            // The closing jump needs x17, so the prologue must not produce a value in x16/x17.
            const auto scratch = [](std::uint32_t r) { return (r & 30) == 16; };
            if (scratch(w & 31) || ((w & 0x3a400000) == 0x28400000 && scratch(w >> 10 & 31))) return 0;
            put(w);
        }
    }
    jump(end, false);
    return n <= capacity ? n : 0;
}

namespace {

constexpr std::size_t kPage = 0x4000;
constexpr std::size_t kSlot = 48;  // words per trampoline

// Rewriting signed code in place cannot be made executable again, so publish edited page copies.
bool replace_pages(std::uintptr_t begin, std::size_t size, const std::vector<std::pair<std::uintptr_t, std::uint32_t>>& edits) {
    const auto task = mach_task_self();
    mach_vm_address_t copy = 0;
    if (mach_vm_allocate(task, &copy, size, VM_FLAGS_ANYWHERE)) return false;
    std::memcpy(reinterpret_cast<void*>(copy), reinterpret_cast<void*>(begin), size);
    for (const auto& [address, word] : edits)
        if (address >= begin && address < begin + size)
            std::memcpy(reinterpret_cast<void*>(copy + (address - begin)), &word, 4);
    mach_vm_address_t where = begin;
    vm_prot_t current = 0, maximum = 0;
    const bool ok = !mach_vm_protect(task, copy, size, false, VM_PROT_READ | VM_PROT_EXECUTE) &&
        !mach_vm_remap(task, &where, size, 0, VM_FLAGS_FIXED | VM_FLAGS_OVERWRITE, task, copy, true,
                       &current, &maximum, VM_INHERIT_COPY) && where == begin;
    mach_vm_deallocate(task, copy, size);
    if (ok) sys_icache_invalidate(reinterpret_cast<void*>(begin), size);
    return ok;
}

} // namespace

bool install(const Hook* hooks, std::size_t count) {
    if (!count) return true;
    const auto task = mach_task_self();
    const std::size_t bytes = (count * kSlot * 4 + kPage - 1) & ~(kPage - 1);
    mach_vm_address_t pool = 0;
    if (mach_vm_allocate(task, &pool, bytes, VM_FLAGS_ANYWHERE)) return false;
    auto* slots = reinterpret_cast<std::uint32_t*>(pool);
    std::vector<std::pair<std::uintptr_t, std::uint32_t>> edits;
    std::vector<std::uintptr_t> pages;
    for (std::size_t i = 0; i < count; ++i) {
        const auto target = reinterpret_cast<std::uintptr_t>(hooks[i].target);
        if (target < image().text_begin || target + 16 > image().text_end || target % 4 ||
            !relocate(reinterpret_cast<const std::uint32_t*>(target), target, slots + i * kSlot, kSlot)) {
            log("cannot hook entry %zu at %p", i, hooks[i].target);
            mach_vm_deallocate(task, pool, bytes);
            return false;
        }
        const auto to = reinterpret_cast<std::uintptr_t>(hooks[i].replacement);
        const std::uint32_t patch[] = {0x58000050, 0xd61f0200, static_cast<std::uint32_t>(to),  // ldr x16,#8 ; br x16
                                       static_cast<std::uint32_t>(to >> 32)};
        for (unsigned k = 0; k < 4; ++k) edits.emplace_back(target + k * 4, patch[k]);
        for (auto page : {target & ~(kPage - 1), (target + 15) & ~(kPage - 1)}) {
            bool seen = false;
            for (auto p : pages) seen |= p == page;
            if (!seen) pages.push_back(page);
        }
    }
    if (mach_vm_protect(task, pool, bytes, false, VM_PROT_READ | VM_PROT_EXECUTE)) return false;
    sys_icache_invalidate(slots, bytes);
    for (std::size_t i = 0; i < count; ++i) *hooks[i].original = slots + i * kSlot;
    for (std::size_t p = 0; p < pages.size(); ++p) {
        if (replace_pages(pages[p], kPage, edits)) continue;
        log("cannot replace page %#lx", pages[p]);
        std::abort();  // half-installed hooks must never run
    }
    return true;
}

void log(const char* format, ...) {
    static FILE* file = [] {
        const char* path = std::getenv("V3PERF_LOG");
        FILE* f = path && *path ? std::fopen(path, "a") : nullptr;
        return f ? f : stderr;
    }();
    static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_lock(&mutex);
    char stamp[32];
    const std::time_t now = std::time(nullptr);
    std::tm parts{};
    localtime_r(&now, &parts);
    std::strftime(stamp, sizeof(stamp), "%H:%M:%S", &parts);
    std::fprintf(file, "[%s] [v3perf] ", stamp);
    va_list args;
    va_start(args, format);
    std::vfprintf(file, format, args);
    va_end(args);
    std::fputc('\n', file);
    std::fflush(file);
    pthread_mutex_unlock(&mutex);
}

bool counting() {
    static const bool value = std::getenv("V3PERF_SHADOW") || std::getenv("V3PERF_DIAG");
    return value;
}

bool enabled(const char* feature) {
    const char* off = std::getenv("V3PERF_OFF");
    if (!off) return true;
    std::string_view rest = off;
    while (!rest.empty()) {
        const auto comma = rest.find(',');
        const auto item = rest.substr(0, comma);
        if (item == feature || item == "all") return false;
        rest = comma == rest.npos ? std::string_view{} : rest.substr(comma + 1);
    }
    return true;
}

} // namespace v3mac
