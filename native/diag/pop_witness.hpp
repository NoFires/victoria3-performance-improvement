#pragma once
#ifdef V3_PROFILE
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace v3::pop_witness {
using U64 = std::uint64_t;
using Address = std::uintptr_t;

// Two inclusive 72-hour windows. This observes existing records between
// checksum frames; it never requests another native serialization.
inline constexpr unsigned max_rows = 26*3;
struct Config {
    unsigned first{}, second{}, blocks[3]{}, count{1};
    bool contains(unsigned h) const noexcept {
        return first && h%6==0 && (h-first<=72 || h-second<=72);
    }
};
inline Config config;
struct Row {
    U64 generation;
    unsigned role, hour, block, sequence, error, live, tombstone, empty;
    U64 slots, ordered, bag;
};
static_assert(sizeof(Row)==64 && offsetof(Row,slots)==40);
inline Row rows[max_rows]{};
inline std::atomic<unsigned> recorded{}, saved{}, rejected{}, dropped{}, failed{};

inline bool parse(const wchar_t* p, Config& out) noexcept {
    auto number = [&](unsigned& v, unsigned digits) {
        if (*p<L'0' || *p>L'9') return false;
        do {
            const unsigned digit = *p++ - L'0';
            if (!digits-- || v > (INT32_MAX-digit)/10) return false;
            v = v*10+digit;
        } while (*p>=L'0' && *p<=L'9');
        return true;
    };
    Config c{};
    if (!number(c.first,10) || *p++!=L',' || !number(c.second,10) ||
        !c.first || c.first%6 || c.second%6 || c.second<=c.first+72 || c.second>INT32_MAX-72)
        return false;
    c.count = 0;
    while (*p && c.count<3) {
        auto& block = c.blocks[c.count];
        if (*p++!=L',' || !number(block,4) || block>=4096 ||
            (c.count && block<=c.blocks[c.count-1])) return false;
        ++c.count;
    }
    if (*p || (c.count!=1 && c.count!=3)) return false;
    out = c;
    return true;
}

// 1.15.3 population writer: vacant sentinel, 24-bit lookup, generation and
// physical address check before reading any attributes of a live record.
inline constexpr char layout[] =
    "\x8b\x77\x08\x83\xfe\xff\x0f\x84\xe4\x00\x00\x00\x8b\xc6\x25\xff\xff\xff\x00"
    "\x41\x3b\x46\x2c\x73\x1f\x8b\xd0\x48\xc1\xe2\x04\x49\x03\x56\x20\x48\x8b\x4a\x08"
    "\x48\x85\xc9\x74\x0c\x8b\xc6\x25\x00\x00\x00\xff\x39\x42\x04\x74\x07\x48\x8b\x0d"
    "\x49\xb6\xde\x04\x48\x3b\xcf\x48\x8b\xcb\x75\x63";

inline void prepare(const unsigned char* base) noexcept {
    wchar_t spec[40]{};
    config = {};
    const auto n = GetEnvironmentVariableW(L"V3PERF_POP_WITNESS",spec,40);
    if (n && (n>=40 || std::memcmp(base+0xebb5c0,layout,sizeof(layout)-1) || !parse(spec,config)))
        ++failed;
}

inline bool checked(Address p, Address offset, void* value, std::size_t bytes) noexcept {
    if (!p || p%alignof(Address) || p>UINTPTR_MAX-offset || p+offset>UINTPTR_MAX-bytes) return false;
    SIZE_T n{};
    return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<const void*>(p+offset),
                             value,bytes,&n) && n==bytes;
}

struct Database {
    Address vtable, pages;
    unsigned unused, count;
    Address pad, entries;
    unsigned reserved, limit;
    unsigned char rest[32], parallel;
};
struct Entry { unsigned pad, generation; Address object; };
struct Pop {
    Address pad;
    unsigned id, unused;
    Address type;
    unsigned char rest[40];
    unsigned state, a, culture, b, c, d;
};
static_assert(offsetof(Database,count)==0x14 && offsetof(Database,entries)==0x20 &&
              offsetof(Database,limit)==0x2c && offsetof(Database,parallel)==0x50);
static_assert(sizeof(Entry)==16 && sizeof(Pop)==0x58 && offsetof(Pop,type)==0x10 &&
              offsetof(Pop,state)==0x40 && offsetof(Pop,culture)==0x48);
struct Attributes {
    unsigned state, type, culture;
    auto operator<=>(const Attributes&) const = default;
};
inline void mix(U64& h, unsigned value) noexcept {
    for (unsigned i=0; i<32; i+=8) h = (h ^ ((value>>i)&255)) * 1099511628211ULL;
}
inline void mix(U64& h, Attributes a) noexcept {
    mix(h,a.state);
    mix(h,a.type);
    mix(h,a.culture);
}

struct Copy {
    Pop (&page)[1024];
    Attributes (&attrs)[1024];
    bool whole{};
};

template<auto Read = checked>
inline unsigned capture(const unsigned char* base, const unsigned char* state, Row& row,
                        Copy* copy = nullptr) noexcept {
    Database db{};
    Address page{};
    if (!Read(Address(state),0x1590,&db,sizeof db) || db.vtable!=Address(base+0x4711ff8) ||
        db.parallel!=1 || row.block>=db.count || db.count>4096 ||
        !db.entries || !db.limit || db.limit>(1u<<24) ||
        !Read(db.pages,row.block*sizeof(Address),&page,sizeof page) || !page) return 1;
    Attributes local[1024];
    auto* attrs = copy ? copy->attrs : local;
    const bool whole = copy && (copy->whole = Read(page,0,copy->page,sizeof copy->page));
    // One bounded page slice, and one slice of the lookup table. The latter
    // follows the ID rather than assuming consecutive physical and logical slots.
    constexpr unsigned width = 64;
    Pop pops[width];
    Entry entries[width];
    unsigned start = UINT32_MAX;
    row.live = row.tombstone = row.empty = 0;
    row.slots = row.ordered = row.bag = 14695981039346656037ULL;
    for (unsigned i=0; i<1024; ++i) {
        const auto offset = i*sizeof(Pop);
        if (!whole && i%width==0 && !Read(page,offset,pops,sizeof pops)) return 2;
        const auto& pop = whole ? copy->page[i] : pops[i%width];
        if (pop.id==UINT32_MAX) {
            ++row.empty;
            mix(row.slots,0);
            continue;
        }
        const auto id = pop.id & 0xffffffu, generation = pop.id & 0xff000000u;
        Entry e{};
        if (id<db.limit) {
            if (id/width*width != start) {
                start = id/width*width;
                const auto count = (std::min)(width,db.limit-start);
                if (!Read(db.entries,start*sizeof(Entry),entries,count*sizeof(Entry))) return 3;
            }
            e = entries[id-start];
        }
        if (!e.object || e.generation!=generation || e.object!=page+offset) {
            ++row.tombstone;
            mix(row.slots,1);
            mix(row.slots,generation | (row.block*1024+i));
            continue;
        }
        unsigned type{};
        if (!Read(pop.type,0x10,&type,sizeof type)) return 4;
        mix(row.slots,2);
        mix(row.slots,pop.id);
        const Attributes a{pop.state,type,pop.culture};
        attrs[row.live++] = a;
        if (!copy) mix(row.ordered,a);
    }
    if (copy) return 0;
    std::sort(attrs,attrs+row.live);
    for (unsigned i=0; i<row.live; ++i) mix(row.bag,attrs[i]);
    return 0;
}
} // namespace v3::pop_witness
#endif
