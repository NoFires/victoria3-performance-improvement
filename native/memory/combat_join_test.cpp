#include "combat_join.hpp"
#include <array>
#include <bit>
#include <cassert>
#include <cstdio>
#include <random>

using namespace v3::combat_join;

namespace {
template<class T> void write(Ptr p, T x) { std::memcpy(p, &x, sizeof x); }
struct Table {
    Byte data[0x28]{};
    Byte rows[24 * 9]{};
    std::array<Q, 8> values{};
    explicit Table(int n = 0) {
        write(data+8, rows);
        write(data+0x14, uint32_t{7});
        for (Word k=0; k<8; ++k) {
            auto p = rows + (v3::combat_leaf::hash(k) & 7) * 24;
            p[4]=1;
            write(p+8, k);
            values[k]=n*100+k;
            write(p+16, values[k]);
        }
    }
    void randomize(std::mt19937_64& rng) {
        for (Word k=0; k<8; ++k) {
            auto p = rows + (v3::combat_leaf::hash(k) & 7) * 24;
            values[k]=Q(rng());
            write(p+16, values[k]);
        }
    }
};

static Q multiply(Q a,Q b) {
    if (a<b) std::swap(a,b);
    const Q whole=a/100000;
    const Q part=Q(U(a%100000)*U(b));
    return Q(U(whole)*U(b)+U(part/100000));
}

void totals() {
    constexpr Q edge[]{INT64_MIN,INT64_MIN+1,-3037000500,-3037000499,-100001,-100000,-99999,
                       -1,0,1,100000,3037000499,3037000500,INT64_MAX-100000,INT64_MAX};
    std::mt19937_64 rng(90043);
    for (int i=0; i<65536; ++i) {
        const Q a=i<3375?edge[i%15]:Q(rng());
        const Q b=i<3375?edge[(i/15)%15]:Q(rng());
        const Q c=i<3375?edge[i/225]:Q(rng());
        Q x=a;
        Q y=Q(U(b)+100000u);
        if(y<0) y=0;
        if (x && y && !multiply(x,y)) {
            x=x>0?1:-1;
            y=100000;
        }
        assert(finish_score(U(a),U(b),c)==multiply(multiply(x,y),multiply(c,100000)));
    }
}

void direct_keys() {
    assert(primary(0xa9c0ee) && primary(0xa9c1de) && !primary(0xa9c0ef));
    Keys keys{11,22,33,44,55,66,77,88};
    const auto a=keys.left(), b=keys.right();
    assert(a.last-a.first==3 && b.last-b.first==5 && keys.active());
    assert(a.first[0]==11 && a.first[1]==33 && a.first[2]==55);
    assert(b.first[0]==22 && b.first[1]==44 && b.first[2]==66 && b.first[3]==77 && b.first[4]==88);
    Keys none{65535,65535,65535,65535,65535,65535,65535,65535};
    assert(!none.active());
    std::mt19937_64 rng(1209);
    constexpr Q edge[]{INT64_MIN,INT64_MIN+1,-3037000500,-3037000499,-1,0,1,100000,
                       3037000499,3037000500,INT64_MAX};
    for (int i=0;i<32768;++i) {
        const Q v=i<121?edge[i%11]:Q(rng());
        const Q scale=i<121?edge[i/11]:(i%2 ? 100000:Q(rng()));
        const Q minimum=i<121?INT64_MIN:Q(rng());
        const Q wanted=scale==100000 ? v : multiply(v,scale);
        assert(scaled(v,minimum,scale)==(wanted<minimum?minimum:wanted));
    }
}

void rows() {
    std::mt19937_64 rng(105010);
    Table t[8];
    for (int i=0;i<32000;++i) {
        for(auto& table:t) table.randomize(rng);
        Q x=Q(rng()),y=Q(rng());
        Tables set{t[0].data,t[1].data,t[2].data,t[3].data,
                   (i&1)?t[4].data:nullptr,(i&2)?t[5].data:nullptr,t[6].data,t[7].data,x,y};
        Word keys[]{0,1,1,0xffff,0xff22,Word(rng()%8),Word(rng()%8),7};
        U expected=0;
        for (Word key : keys) if(key<8) {
            for(int k=0;k<4;++k) expected+=U(t[k].values[key]);
            if(i&1) expected+=U(t[4].values[key]);
            if(i&2) expected+=U(t[5].values[key]);
            if(x>0) expected+=U(multiply(t[6].values[key],x));
            if(y>0) expected+=U(multiply(t[7].values[key],y));
        }
        Range r{keys,keys+8};
        assert(valid(&r) && has_key(r));
        assert(set.total<false>(r)==expected && set.total<true>(r)==expected);
    }
}
int refs;
Byte handles[3][24]{};
void release(Ptr* value) {
    assert(*value==handles[--refs]);
    assert(read<uint32_t>(*value+8)==1);
    write(*value+8,0u);
}
struct EmployerChange {
    static inline Byte image[0x5d08358], army[0x400], job[0x268], work[0x58];
    static inline int formations;
    static Ptr formation(Ptr) { return ++formations == 1 ? army : nullptr; }
    static Ptr building(Ptr id) {
        write(id-0x4c+0x40, Ptr{});
        return job;
    }
    static bool fighting(Ptr) { return false; }
    template<class T> T at(uintptr_t key) const {
        switch (key) {
            case 0x80f450: return std::bit_cast<T>(&formation);
            case 0x98bb30: return std::bit_cast<T>(&building);
            case 0xa9bc60: return std::bit_cast<T>(&fighting);
            case 0x798590: return std::bit_cast<T>(&release);
            default: return nullptr;
        }
    }
};
void owner_change() {
    Byte unit[0x60]{}, type[0xf8]{}, owner[0x58]{};
    write(unit+0x30,type);
    write(unit+0x40,owner);
    write(EmployerChange::army+0x398,handles[0]);
    write(EmployerChange::image+0x5d08350,handles[1]);
    write(EmployerChange::job+0x260,EmployerChange::work);
    write(EmployerChange::work+0x50,handles[2]);
    refs=3;
    Q score=42;
    assert(!calculate(EmployerChange{},unit,&score,{},{},nullptr,0));
    assert(!refs && score==42 && EmployerChange::formations==1);
}
void guards() {
    assert(known(0xa9f0be) && known(0xa9b310) && !known(0xa9f0bf) && !known(0x1b4389d));
    Word ids[65]{0xffff,0xffff};
    Range r{ids,ids+2};
    assert(valid(&r) && !has_key(r));
    r.last=ids+65;
    assert(!valid(&r));
    r.first=ids+1;
    r.last=ids;
    assert(!valid(&r) && !valid(nullptr));
    try {
        Held a(handles[refs++],release);
        Held b(handles[refs++],release);
        Held c(handles[refs++],release);
        throw 1;
    } catch (int) {}
    assert(!refs);
}
}
int main() {
    totals();
    direct_keys();
    guards();
    owner_change();
    rows();
    std::puts("combat_join: 32768 scale/floor cases, 32000 generated cases, 2 ranges, optionals, duplicate IDs, signed wrap and unwind OK");
    return 0;
}
