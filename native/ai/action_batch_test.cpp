#ifdef NDEBUG
#undef NDEBUG
#endif
#include "action_batch.hpp"
#include "region_batch.hpp"
#include <cassert>
#include <cstdio>
#include <thread>
#include <vector>
#include <climits>

using namespace v3::action_batch;

static void test_navy_prepare() {
    Layout layout;
    for (unsigned i=0;i<limit;++i)
        assert(layout.append(i==1 || i==63 ? 0x16 : i==22 ? 0x26 : 0x19));
    Slot slot;
    assert(slot.claim());
    slot.submit(layout);
    const NavyQuery first{&slot,7,0,0};
    assert(!prepare_navy(first).source.slot);
    cpu_table(layout.input,slot.table);
    assert(slot.finish(true));
    assert(!prepare_navy({&slot,7,INT_MAX,0}).source.slot);

    // Workers see no formation flags, dynamic periods or game output buffers.
    NavyQuery queries[phases];
    NavyPlan plans[phases];
    for (unsigned n=0;n<phases;++n) queries[n]={&slot,7,UINT_MAX,n+1};
    std::thread workers[4];
    for (unsigned w=0;w<4;++w) workers[w]=std::thread([&,w] {
        for (unsigned n=w*phases/4;n<(w+1)*phases/4;++n)
            plans[n]=prepare_navy(queries[n]);
    });
    for (auto& worker:workers) worker.join();

    const auto owner=std::this_thread::get_id();
    unsigned flags=0;
    for (unsigned n=0;n<phases;++n) {
        Mask expected=0, pending=0, actual=0;
        for (unsigned i:{1u,22u,63u}) {
            const unsigned period=i==22 ? 12 : 30;
            if ((n+i)%period) pending|=Mask{1}<<i;
            if (!((n+i)%period) || (flags & (i==22 ? 2 : 1))) expected|=Mask{1}<<i;
        }
        auto current=[&](unsigned i) {
            assert(std::this_thread::get_id()==owner && pending && i==unsigned(std::countr_zero(pending)));
            pending&=pending-1;
            return flags & (i==22 ? 2 : 1) ? 1 : i==22 ? 12 : 30;
        };
        assert(select_navy(plans[n],queries[n],0,0x165be55,false,1,3,current,actual));
        assert(!pending && actual==expected);
        // The next formation observes state committed by the previous one.
        flags=(flags+1+std::popcount(actual))&3;
    }

    Mask unchanged=77;
    auto never=[](unsigned) { assert(false); return 1; };
    const auto plan=prepare_navy(first);
    for (auto caller:{0x165c565u,0x165be54u,0x165be56u})
        assert(!select_navy(plan,first,0,caller,false,1,3,never,unchanged));
    Mask mp_out=0;
    auto mp_period=[](unsigned i) { return i==22 ? 12 : 30; };
    assert(select_navy(plan,first,1,0x165be55,false,1,3,mp_period,mp_out));
    assert(select_navy(plan,first,2,0x165be55,false,1,3,mp_period,mp_out));
    assert(!select_navy(plan,first,3,0x165be55,false,1,3,never,unchanged));
    assert(!select_navy(plan,first,0,0x165be55,true,1,3,never,unchanged));
    assert(!select_navy(plan,first,0,0x165be55,false,0,3,never,unchanged));
    Slot other;
    for (NavyQuery stale : {NavyQuery{&other,7,0,0},NavyQuery{&slot,8,0,0},
                            NavyQuery{&slot,7,1,0},NavyQuery{&slot,7,0,1}})
        assert(!select_navy(plan,stale,0,0x165be55,false,1,3,never,unchanged));
    assert(!select_navy(plan,first,0,0x165be55,false,1,2,[](unsigned){ return 1; },unchanged));
    assert(!select_navy(plan,first,0,0x165be55,false,1,3,[](unsigned){ return 99; },unchanged));
    assert(unchanged==77);
}

static void test_snapshot_lifetime() {
    using region::Check;
    region::SnapshotState state;
    unsigned reads=0;
    const auto gather=[&] { ++reads; return true; };
    const auto different=[] { return false; };
    const auto same=[] { return true; };
    assert(state.before_reuse(gather,same)==Check::unchanged && !reads);
    // Last action after the last lookup: no stale read and no exit failure.
    state.dirty=true;
    assert(state.exit_ok([&] { ++reads; return false; }) && !reads);
    state={};
    assert(!state.exit_ok(different));
    assert(state.exit_ok(same));
    // A successful recheck must re-arm the strict exit audit.
    state.dirty=true;
    assert(state.before_reuse(gather,same)==Check::unchanged && reads==1);
    assert(!state.dirty && !state.invalid && !state.exit_ok(different));
    state.dirty=true;
    assert(state.before_reuse(gather,different)==Check::expired && reads==2);
    assert(state.invalid && state.exit_ok(different));
    assert(state.before_reuse(gather,same)==Check::expired && reads==2);
    // Re-entry and a failed read also stop reuse. The next pass starts clean.
    state={};
    state.dirty=true;
    assert(state.before_reuse(different,same)==Check::failed && state.invalid);
    state={};
    assert(state.before_reuse(gather,same)==Check::unchanged && reads==2);
    state.invalid=true;
    assert(state.exit_ok(different));
}

int main() {
    test_snapshot_lifetime();
    test_navy_prepare();
    static_assert(ordinary[0x34]==100 && ordinary[0x37]==30);
    static_assert(alternate(0x16)==1 && alternate(0x26)==1);
    static_assert(alternate(0x19)==4 && alternate(0x1a)==30);
    assert(eligible(0,0x165be55,false,1) && eligible(0,0x165c565,false,2));
    assert(eligible(1,0x165be55,false,1) && eligible(2,0x165c565,false,2));
    assert(!eligible(3,0x165be55,false,1) && !eligible(3,0x165c565,false,2));
    assert(!eligible(0,0x165be54,false,1) && !eligible(0,0x165be55,true,1));
    assert(!eligible(0,0x165be55,false,0));
    assert(fits(0,0,0) && fits(3,6,3) && !fits(3,6,4) && !fits(-1,6,1));
    assert(!fits(2,1,0) && !fits(1,INT_MAX,UINT_MAX));
    assert(phase_of(UINT_MAX,2,64)==1 && phase_of(0,-1,1)==599);
    assert(phase_of(INT_MAX,0,1)>=0 && phase_of(INT_MAX,0,2)<0);
    assert(phase_of(0,0,0)<0 && phase_of(0,0,65)<0 && phase_of(INT_MAX,1,64)>=0);
    for (unsigned n: {1u,2u,31u,32u,33u,59u,63u,64u}) {
        Layout layout;
        assert(!layout.append(kinds));
        for (unsigned i=0;i<n;i++) assert(layout.append(i<kinds ? (i*7)%kinds : navy_b));
        if (n==limit) assert(!layout.append(1));
        Slot slot;
        assert(slot.claim() && !slot.claim());
        slot.submit(layout);
        cpu_table(layout.input,slot.table);
        assert(slot.finish(true));
        for (int t=-600;t<600;t++) {
            for (bool naval:{false,true}) for (unsigned flags=0;flags<16;flags++) {
                auto choose=[&](unsigned i) {
                    const auto id=layout.ids[i];
                    const unsigned index=id==0x16?0:id==0x26?1:id==0x19?2:3;
                    return flags>>index & 1 ? alternate(id) : ordinary[id];
                };
                Mask expected=0, actual=0;
                for (unsigned i=0;i<n;i++) {
                    if (naval && layout.ids[i]!=0x16 && layout.ids[i]!=0x26) continue;
                    if ((t+int(i))%choose(i)==0) expected|=Mask{1}<<i;
                }
                assert(select(layout,slot.table.rows[phase_of(0,t,n)],naval,choose,actual));
                assert(actual==expected);
            }
        }
        slot.table.rows[599].normal^=1;
        assert(!check(layout.input,slot.table));
    }
    region::RegionIndex index;
    assert(!index.insert(0,0));
    for(unsigned i=0;i<region::width;++i) {
        const auto key=std::uintptr_t{0x1000}+4096*i;
        assert(index.insert(key,i) && !index.insert(key,i));
        assert(index.find(key)==i);
    }
    assert(index.find(0)==region::width && index.find(16)==region::width);
    assert(!index.insert(16,region::width));
    region::Input countries;
    region::Output expected;
    assert(!region::reduce(countries,expected,0));
    assert(!region::reduce(countries,expected,region::capacity+1));
    countries.rank[0]=8;
    assert(!region::reduce(countries,expected,1));
    for (unsigned n:{1u,2u,31u,32u,33u,446u,511u,512u,513u,1023u,1024u}) {
        for (unsigned i=0;i<n;i++) {
            countries.rank[i]=(i*7+5)%region::levels;
            countries.subject[i]=i%3; // 2 means unknown
            countries.local[i]=Mask{1}<<((i*13+63)%64);
            if (i%7==1) countries.local[i]|=Mask{1}<<((i*27+5)%64);
        }
        assert(region::reduce(countries,expected,n));

        for (unsigned rank=0;rank<region::levels;rank++) {
            Mask brute=0,independent=0;
            for(unsigned j=0;j<n;j++) {
                if (countries.rank[j]>=rank) continue;
                brute|=countries.local[j];
                if(countries.subject[j]!=1) independent|=countries.local[j];
            }
            assert(brute==expected.lower[rank]);
            assert(independent==expected.independent[rank]);
        }
    }
    using region::Decision;
    region::Output table{};
    table.lower[4]=Mask{1}<<63;
    assert(region::decide(0,0,0,4,table)==Decision::native);
    assert(region::decide(5,0,0,4,table)==Decision::native);
    assert(region::decide(1,0,0,4,table)==Decision::no_claim);
    assert(region::decide(1,-1,0,4,table)==Decision::native);
    assert(region::decide(1,1,0,4,table)==Decision::native);
    for (unsigned k=2;k<=4;k++) {
        assert(region::decide(k,0,0,4,table)==Decision::no_lower);
        assert(region::decide(k,0,64,4,table)==Decision::native);
        assert(region::decide(k,0,0,8,table)==Decision::native);
        assert(region::decide(k,0,63,4,table)==(k==3?Decision::native:Decision::subjects_only));
    }
    table.independent[4]=table.lower[4];
    assert(region::decide(4,0,63,4,table)==Decision::native);
    Layout key;
    assert(key.append(navy_a));
    Mask mask;
    assert(!select(key,calculate(key.input,1),false,[](unsigned){return 99;},mask));
    Slot rejected;
    assert(rejected.claim());
    rejected.submit(key);
    assert(!rejected.finish(false) && rejected.state==State::failed);
    Slot shared;
    std::atomic<unsigned> owners{};
    std::vector<std::thread> jobs;
    for (int i=0;i<8;i++) jobs.emplace_back([&] {
        if (shared.claim()) {
            ++owners;
            shared.submit(key);
            cpu_table(key.input,shared.table);
            assert(shared.finish(true));
        }
        while (shared.state.load(std::memory_order_acquire)!=State::ready) std::this_thread::yield();
        assert(shared.layout.count==1 && check(key.input,shared.table));
    });
    for (auto& j:jobs) j.join();
    assert(owners==1);
    std::puts("PASS offline AI: 600 phases, 16 dynamic patterns, wrap, MP, publication, region masks and invalidation");
}
