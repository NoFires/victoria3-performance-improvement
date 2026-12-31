// Offline model of the value-copy path only. No game process or DLL is loaded.
#include "lookup.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdio>
#include <thread>

using namespace v3::migration;
constexpr std::uintptr_t image = 0x140000000ULL;
struct Header { std::uintptr_t unused; Fields f; };
struct Slot { std::uint32_t probe, key, value; };
static_assert(sizeof(Slot) == 12 && sizeof(Header) == 40);
thread_local int allocated, released, copied;
static Slot* slots(const Header& t) { return reinterpret_cast<Slot*>(t.f.slots); }
static Header blank() {
    return {0, {image+0x5cac448, 0, 0, 0, {}, 0x3f666666, image+0x5439dc0}};
}
static void reserve(Header& t, unsigned cap) {
    assert(std::has_single_bit(cap));
    t.f.mask=cap-1;
    t.f.probe=std::bit_width(t.f.mask)+2;
    auto* data=new Slot[cap+t.f.probe+1]{};
    data[cap+t.f.probe].probe=255;
    t.f.slots=reinterpret_cast<std::uintptr_t>(data);
    ++allocated;
}
static void reserve_bits(void* dst, int bits) {
    reserve(*static_cast<Header*>(dst), 1u << bits);
}
static void release(Header& t) {
    if (t.f.slots != image+0x5cac448) {
        delete[] slots(t);
        ++released;
    }
    t=blank();
}
static unsigned index_of(const Header& t, unsigned key) {
    unsigned h=0x811c9dc5;
    for (unsigned j=0; j<32; j+=8) h=(h^((key>>j)&255))*0x1000193;
    return h & t.f.mask;
}
static unsigned get(const Header& t, unsigned key, unsigned fallback) {
    if (!t.f.count) return fallback;
    auto* s=slots(t)+index_of(t,key);
    for (unsigned d=1; d<=s->probe; ++d,++s) {
        if (s->key==key) return s->value;
    }
    return fallback;
}
static void insert(Header& t, unsigned key, unsigned value, bool assign) {
    Slot item{1,key,value};
    auto* s=slots(t)+index_of(t,key);
    for (;s->probe;++s) {
        assert(item.probe<=t.f.probe && s->probe!=255);
        if (s->key==item.key) {
            if (assign) s->value=item.value;
            return;
        }
        if (s->probe<item.probe) std::swap(item,*s);
        ++item.probe;
    }
    *s=item;
    ++t.f.count;
}
static const void* empty(void* dst, const void* src) {
    auto& d=*static_cast<Header*>(dst);
    d.f=blank().f;
    d.f.load=static_cast<const Header*>(src)->f.load;
    return dst;
}
static const void* original(void* dst, const void* src) {
    empty(dst,src);
    const auto& s=*static_cast<const Header*>(src);
    auto& d=*static_cast<Header*>(dst);
    if (s.f.count>0) {
        reserve(d,std::bit_ceil(std::max(8u,static_cast<unsigned>(1.9f*s.f.count+1.f))));
        int n=s.f.count;
        for (auto* p=slots(s);n;++p) {
            if (!p->probe) continue;
            assert(p->probe!=255);
            insert(d,p->key,p->value,false);
            --n;
            ++copied;
        }
    }
    return dst;
}
static const void** find_slot(const void* table, const void** out, const void* key) {
    auto& t=*static_cast<const Header*>(table);
    unsigned id=*static_cast<const unsigned*>(key);
    auto p=slots(t)+index_of(t,id);
    for (unsigned d=1; d<=p->probe; ++d,++p) {
        if (p->key==id) { *out=p; return out; }
    }
    *out=reinterpret_cast<const void*>(end_slot(t.f));
    return out;
}
static void exercise(unsigned salt) {
    for (unsigned n : {0,1,2,7,12,24,32,128,256}) {
        auto s=blank();
        if (n) reserve(s,1024);
        for (unsigned i=0;i<n;++i) {
            insert(s,i,salt+i,true);
            insert(s,i,(salt^i)*12345u,true);
        }
        assert(s.f.count==static_cast<int>(n));
        for (auto ret : {outer_return,inner_return}) {
            auto first=blank(), second=blank(), tmp=blank(), result=blank();
            auto a=allocated, c=copied;
            const auto* p=original(&first,&s);
            original(&second,p);
            release(first);
            assert(allocated-a==(n?2:0) && copied-c==2*static_cast<int>(n));
            a=allocated; c=copied;
            auto before=s;
            p=copy_or_forward(image,ret,&tmp,&s,original,empty);
            assert(p==(n?&s:&tmp));
            assert(tmp.f.count==0 && tmp.f.slots==image+0x5cac448);
            auto second_ret=ret==outer_return?0x14ee575u:0x14eea73u;
            assert(!copy_slots(image,second_ret,&result,p,empty,reserve_bits));
            Lookup sparse;
            assert(!sparse.bind(image,second_ret,&result,p));
            assert(copy_or_forward(image,second_ret,&result,p,original,empty)==&result);
            assert(allocated-a==(n?1:0) && copied-c==static_cast<int>(n));
            assert(!std::memcmp(&before,&s,sizeof(s)));
            release(tmp);
            auto contiguous=blank();
            assert(copy_slots(image,second_ret,&contiguous,&second,empty,reserve_bits)==(n!=0));
            if (n) {
                assert(contiguous.f.slots!=second.f.slots && contiguous.f.mask==second.f.mask);
                assert(contiguous.f.count==second.f.count);
                assert(!std::memcmp(slots(contiguous),slots(second),
                                   (second.f.mask+second.f.probe+2)*sizeof(Slot)));
            }
            const auto site=ret==outer_return?outer_find:inner_find;
            for (unsigned id=0; n && id<=n; ++id) {
                struct Frame { Header dst; std::byte pad[0x200]; } frame{};
                Lookup token, item;
                assert(token.bind(image,second_ret,&frame.dst,&second));
                assert(!token.take(site+1,&frame.dst,item));
                assert(!token.take(site,&s,item));
                assert(token.take(site,&frame.dst,item));
                assert(!token.take(site,&frame.dst,item));
                const void* hit=nullptr;
                assert(item.read(find_slot,image,&hit,&id)==&hit);
                if (id==n) assert(reinterpret_cast<uintptr_t>(hit)==image+0x5cac454);
                else assert(static_cast<const Slot*>(hit)->value==(salt^id)*12345u);
                assert(token.bind(image,second_ret,&frame.dst,&second));
                assert(!token.bind(image,second_ret,&frame.dst,&second) && !token.table);
                assert(!token.bind(image,second_ret,&frame.dst,frame.pad+0xb0-sizeof(Header)));
                assert(!token.bind(image,second_ret,&frame.dst,frame.pad+0xd8-sizeof(Header)));
            }
            assert(!n || (result.f.slots!=s.f.slots && result.f.slots!=second.f.slots));
            for (unsigned i=0;i<=n;++i) {
                unsigned expected=i==n?0xbadu:(salt^i)*12345u;
                assert(get(second,i,0xbadu)==expected);
                assert(get(result,i,0xbadu)==expected);
                assert(get(contiguous,i,0xbadu)==expected);
                assert(get(s,i,0xbadu)==expected);
            }
            if (n) {
                insert(result,0,0x77777777,true);
                assert(get(s,0,0)==salt*12345u);
            }
            release(second);
            release(result);
            release(contiguous);
        }
        release(s);
        assert(allocated==released);
    }
}
int main() {
    for (unsigned capacity : {8u, 16u, 32u, 64u, 128u}) {
        auto src=blank(), dst=blank();
        reserve(src,capacity);
        for (unsigned n=0; n<capacity-1; ++n) {
            insert(src,n,n ^ 0x39f,true);
            const auto requested=std::bit_ceil(std::max(8u,static_cast<unsigned>(1.9f*(n+1)+1.f)));
            const bool fits=capacity<=requested && static_cast<float>(n+1)/(capacity-1)<=.9f;
            size_t bytes=0;
            assert(copy_slots(image,0x14ee575,&dst,&src,empty,reserve_bits,&bytes)==fits);
            if (fits) {
                assert(dst.f.slots!=src.f.slots && dst.f.mask==src.f.mask);
                assert((bytes>0)==(requested>capacity));
                for (unsigned j=0; j<=n; ++j) assert(get(dst,j,0)==(j^0x39f));
                assert(get(dst,n+1,0xbaad)==0xbaad);
                release(dst);
            } else assert(!bytes && dst.f.slots==image+0x5cac448);
        }
        release(src);
    }
    auto src=blank(),dst=blank();
    reserve(src,8);
    insert(src,7,12,true);
    auto* tail=slots(src)+src.f.mask+src.f.probe;
    for (int pos : {0,1}) {
        auto before=tail[pos].probe;
        tail[pos].probe=42;
        assert(!copy_slots(image,0x14ee575,&dst,&src,empty,reserve_bits));
        assert(dst.f.slots==image+0x5cac448);
        tail[pos].probe=before;
    }
    release(src);
    reserve(src,16);
    insert(src,7,12,true);
    assert(eligible(image,outer_return,&dst,&src));
    assert(!eligible(image,outer_return,&src,&src));
    assert(!eligible(image,inner_return,slots(src),&src));
    assert(!eligible(image,outer_return,nullptr,&src));
    assert(!eligible(image,outer_return,&dst,nullptr));
    for (auto ret : {0u,0x14ee575u,0x14eea55u,0x14eea73u,0x14ee547u}) {
        assert(copy_or_forward(image,ret,&dst,&src,original,empty)==&dst);
        assert(get(dst,7,0)==12);
        release(dst);
    }
    for (int i=0;i<8;++i) {
        auto bad=src;
        switch(i) {
            case 0: bad.f.count=-1; break;
            case 1: bad.f.mask=12; break;
            case 2: ++bad.f.probe; break;
            case 3: bad.f.slots=0; break;
            case 4: bad.f.slots=image+0x5cac448; break;
            case 5: ++bad.f.allocator; break;
            case 6: ++bad.f.load; break;
            case 7: bad.f.count=50; break;
        }
        assert(!eligible(image,inner_return,&dst,&bad));
        assert(!copy_slots(image,0x14ee575,&dst,&bad,empty,reserve_bits));
    }
    assert(!copy_slots(image,outer_return,&dst,&src,empty,reserve_bits));
    assert(!copy_slots(image,0x14ee575,&src,&src,empty,reserve_bits));
    assert(!copy_slots(image,0x14ee575,&dst,&src,empty,nullptr));
    release(src);
    assert(allocated==released);
    std::array<std::thread,8> threads;
    for (unsigned i=0;i<threads.size();++i) threads[i]=std::thread(exercise,i+1);
    for (auto& t:threads) t.join();
    std::puts("Migration model: 144 cases, including 16 empty, 8 concurrent callers, fallbacks and cleanup OK");
}
