#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "region_order.hpp"
#include <algorithm>
#include <array>
#include <cassert>
#include <stdexcept>
#include <thread>
using namespace v3::region_order;

static unsigned char base[0x5c9d6dc],app[0x610],logic[0x160],state[0x4970],regions[32][32];
static const void* list[64];
static unsigned calls,creates,removes;
static bool abort_hook, missing_original, swap_session, swap_role, throwing, nested, replaced;
template<class T> static void put(unsigned char* p,unsigned off,T value) {
    std::memcpy(p+off,&value,sizeof value);
}
static uintptr_t WINAPI native(void* self,void* date);
extern "C" MH_STATUS WINAPI MH_CreateHook(LPVOID addr,LPVOID,LPVOID* out) {
    assert(addr==base+rva);
    ++creates;
    *out=missing_original ? nullptr : reinterpret_cast<LPVOID>(native);
    return abort_hook ? MH_ERROR_UNSUPPORTED_FUNCTION : MH_OK;
}
extern "C" MH_STATUS WINAPI MH_RemoveHook(LPVOID addr) {
    assert(addr==base+rva);
    ++removes;
    return MH_OK;
}

static uintptr_t WINAPI native(void* self,void* date) {
    assert(self==logic && date==logic+8);
    ++calls;
    if (throwing) throw std::runtime_error("native failure");
    if (swap_session) ++v3::session_reset::g_session_gen;
    if (swap_role) base[0x5c9d578]=1;
    if (nested) {
        nested=false;
        dispatch(self,date,base+0x1478908);
        assert(list[0]==regions[2]);
    }
    if (replaced) {
        // The pre-call vector is inaccessible. Only the final vector is valid.
        put(state,0x4958,list);
        put(state,0x4964,2);
    }
    SetLastError(703);
    return 0x123456789abcdef0ULL;
}
static void execute(bool expected=true) {
    auto n=calls;
    assert(dispatch(logic,logic+8,base+0x1478908)==0x123456789abcdef0ULL);
    assert(calls==n+1 && GetLastError()==703);
    if(expected) for(int i=1;i<read<int>(state,0x4964);++i)
        assert(read<int>(list[i-1],0x10)<read<int>(list[i],0x10));
}
static void pair() {
    put(state,0x4964,2);
    list[0]=regions[2];list[1]=regions[0];
}
#ifdef V3_PROFILE
static unsigned reads{};
static bool counted(std::uintptr_t ptr,std::uintptr_t offset,void* out,std::size_t size) {
    ++reads;
    return v3::pop_witness::checked(ptr,offset,out,size);
}
static bool no_whole(std::uintptr_t ptr,std::uintptr_t offset,void* out,std::size_t size) {
    if(size==1024*0x58) { ++reads; return false; }
    return counted(ptr,offset,out,size);
}
static v3::pop_witness::Attributes* no_storage(unsigned) { return nullptr; }
static void witness_test() {
    namespace pw = v3::pop_witness;
    pw::Config config{};
    for(auto spec:{L"",L"0,120,0",L"12,84,0",L"13,96,0",L"12,97,0",L"12,96,4096",
                   L"12,96,",L"12,96,0 ",L"12,96,00000",L"12,4294967382,0",L"12,2147483646,0"})
        assert(!pw::parse(spec,config));
    assert(pw::parse(L"60258984,60259344,159",config));
    assert(pw::parse(L"60258984,60259344,16,81,109",config));
    for(auto spec:{L"12,96,1,2",L"12,96,1,2,3,4",L"12,96,1,1,2",L"12,96,1,3,2",
                   L"12,96,1,2,",L"12,96,1,2,4096",L"12,96,1,2,00003"})
        assert(!pw::parse(spec,config));
    assert(!config.contains(60258978) && config.contains(60258984) && config.contains(60259056));
    assert(!config.contains(60259062) && !config.contains(60259338) && config.contains(60259416));
    assert(!config.contains(60259422));
    assert(!pw::config.first);
    constexpr unsigned h=60258984;
    alignas(8) static unsigned char page[1024*0x58],slots[16*1024],type[2][32];
    auto* db=state+0x1590;
    unsigned char* pages[]={page};
    put(db,0,base+0x4711ff8);
    put(db,8,pages);
    put(db,0x10,1u);
    put(db,0x14,1u);
    put(db,0x20,slots);
    put(db,0x28,8u);
    put(db,0x2c,8u);
    db[0x50]=1;
    std::memset(page,0xff,sizeof page);
    for(unsigned j=0;j<4;++j) {
        put(page,j*0x58+8,0x1000000u+j);
        put(slots,j*16+4,0x1000000u);
        put(slots,j*16+8,page+j*0x58);
    }
    // Unreadable type pointers in vacant slots MUST NOT be followed.
    put(slots,2*16+4,0x2000000u);
    put(slots,3*16+8,page);
    put(page,4*0x58+8,0x1000008u);
    for(unsigned j=0;j<2;++j) {
        put(page,j*0x58+0x10,type[j]);
        put(page,j*0x58+0x40,40u);
        put(page,j*0x58+0x48,50u);
        put(type[j],0x10,j+7u);
    }
    auto sample=[] {
        pw::Row r{};
        assert(!pw::capture(base,state,r));
        assert(r.live==2 && r.tombstone==3 && r.empty==1019);
        return r;
    };
    auto first=sample();
    put(page,0x10,type[1]);
    put(page,0x58+0x10,type[0]);
    auto reordered=sample();
    assert(first.slots==reordered.slots && first.ordered!=reordered.ordered && first.bag==reordered.bag);
    put(page,0x58+0x10,type[1]);
    assert(sample().bag!=first.bag);
    put(page,0x10,type[0]);
    put(page,8,0x2000000u);
    put(slots,4,0x2000000u);
    auto recycled=sample();
    assert(first.slots!=recycled.slots && first.ordered==recycled.ordered && first.bag==recycled.bag);
    put(page,0x48,51u);
    assert(sample().bag!=first.bag);
    put(page,0x48,50u);
    put(page,0x40,41u);
    assert(sample().bag!=first.bag);
    pw::Row r{};
    r.block=1;
    assert(pw::capture(base,state,r));
    r.block=0;
    put(page,0x10,uintptr_t(0x10000));
    assert(pw::capture(base,state,r));
    put(page,0x10,type[0]);
    put(db,0x20,uintptr_t(UINTPTR_MAX-7));
    assert(pw::capture(base,state,r));
    put(db,0x20,slots);
    put(logic,8,h);
    execute();
    assert(!pw::recorded);
    assert(SetEnvironmentVariableW(L"V3PERF_POP_WITNESS",L"60258984,60259344,0"));
    pw::prepare(base);
    assert(!pw::config.first && pw::failed==1);
    std::memcpy(base+0xebb5c0,pw::layout,sizeof(pw::layout)-1);
    pw::prepare(base);
    assert(pw::config.first==h);
    pw::failed=0;
    SetEnvironmentVariableW(L"V3PERF_POP_WITNESS",nullptr);
    put(app,0x5dc,0);
    execute();
    put(app,0x5dc,1);
    assert(!pw::recorded && unowned==1);
    swap_session=true;
    execute();
    swap_session=false;
    assert(!pw::recorded);
    put(logic,8,h-6);
    execute();
    assert(!pw::recorded);
    for(unsigned i=0;i<26;++i) {
        put(logic,8,(i<13?h:60259344u)+6*(i%13));
        db[0x50]=i==25?0:1;
        execute();
        const auto& row=pw::rows[i];
        assert(row.role==1 && row.sequence==i && row.hour==read<unsigned>(logic,8));
        if(i==25) assert(row.error && !row.slots && !row.ordered && !row.bag && !row.live);
        else assert(!row.error && row.live==2 && row.empty==1019);
    }
    execute();
    assert(pw::recorded==26 && pw::rejected==1 && pw::dropped==1);
    db[0x50]=1;
    pw::recorded=0;
    put(logic,8,h+6);
    execute();
    assert(pw::recorded==1 && pw::rows[0].error==6);
    std::memset(page,0xff,sizeof page);
    assert(!pw::capture<counted>(base,state,r) && r.empty==1024 && reads==18);
    put(db,0x2c,1024u);
    for(unsigned i=0;i<1024;++i) {
        put(page,i*0x58+8,0x1000000u+i);
        put(page,i*0x58+0x10,type[0]);
        put(slots,i*16+4,0x1000000u);
        put(slots,i*16+8,page+i*0x58);
    }
    reads=0;
    assert(!pw::capture<counted>(base,state,r) && r.live==1024 && reads==1058);
    namespace rt = v3::pop_runtime;
    static_assert(sizeof(rt::frames) <= 24*1024, "do not retain a population page per witness");
    SetEnvironmentVariableW(L"V3PERF_POP_RUNTIME",L"10");
    rt::prepare();
    reads=0;
    assert(!rt::enabled && !rt::capture<counted>(base,state,r) && reads==1058);
    SetEnvironmentVariableW(L"V3PERF_POP_RUNTIME",L"1");
    rt::prepare();
    reads=0;
    assert(rt::enabled && !rt::capture<counted>(base,state,r) && reads==1043);
    reads=0;
    assert(!rt::capture<no_whole>(base,state,r) && reads==1059 && rt::fallback==1);
    pw::recorded=0;
    pw::Row expected[26]{};
    for(unsigned i=0;i<26;++i) {
        put(logic,8,(i<13?h:60259344u)+6*(i%13));
        if(i==2 || i==3 || i==4) {
            const unsigned count=i==2?1:i==3?16:17;
            for(unsigned j=0;j<count;++j) put(page,j*61*0x58+0x40,i+j);
        }
        if(i==5) { put(page,0x40,5u); put(page,61*0x58+0x40,4u); }
        if(i==6) { put(page,8,0x2000000u); put(slots,4,0x2000000u); }
        if(i==7) ++v3::session_reset::g_session_gen;
        if(i==8) base[0x5c9d578]=2;
        if(i==9) put(page,8,UINT32_MAX);
        db[0x50]=i==10?0:1;
        execute();
        expected[i]=pw::rows[i];
        if(i==10) assert(expected[i].error==1);
        else assert(!expected[i].error && !pw::capture(base,state,expected[i]));
    }
    assert(pw::recorded==26 && !rt::reduced && !pw::saved);
    for(unsigned i=0;i<26;++i) {
        const bool dense=i==0 || i==4 || i==7 || i==8 || i==9 || i==11 || i==13;
        assert(bool(rt::frames[i].full)==dense);
    }
    // A consumer must neither read the live page nor count a retry twice.
    put(db,0x20,uintptr_t(0));
    std::thread worker([&] {
        rt::reduce(4);
        assert(rt::reduced==4 && rt::reused==1 && rt::patched==2);
        assert(!rt::frames[0].full && rt::frames[4].full);
        rt::reduce(4);
        rt::reduce(pw::recorded.load());
    });
    worker.join();
    assert(rt::reduced==25 && rt::off_thread==25 && rt::patched==3 && rt::reused==15);
    for(const auto& f:rt::frames) assert(!f.full);
    assert(!std::memcmp(expected,rt::output,sizeof expected));
    assert(expected[5].bag==expected[4].bag && expected[5].ordered!=expected[4].ordered);
    assert(expected[5].slots!=expected[6].slots && expected[5].ordered==expected[6].ordered);
    put(db,0x20,slots);
    // If the first full page cannot be queued, finish this row from the captured
    // values. The next row must supply a fresh baseline even when unchanged.
    rt::cursor=0;
    pw::Row oom[3]{};
    for(unsigned i=0;i<3;++i) {
        auto& row=pw::rows[i];
        row={1,1,h+6*i,0,i,0,0,0,0,0,0,0};
        oom[i]=row;
        assert(!pw::capture(base,state,oom[i]));
        if(i==0) assert((!rt::capture<counted,no_storage>(base,state,row)));
        else assert(!rt::capture(base,state,row));
    }
    assert(!rt::frames[0].full && rt::frames[1].full && !rt::frames[2].full);
    rt::reduce(3);
    assert(!std::memcmp(oom,rt::output,sizeof oom) && !rt::frames[1].full);
    // An owner change after capture invalidates the tick, including any full page.
    pw::recorded=rt::cursor=0;
    put(logic,8,h);
    assert(!record_witness(logic,state,2,v3::session_reset::generation()+1));
    assert(pw::recorded==1 && rt::frames[0].full);
    rt::reduce(1);
    assert(!rt::frames[0].full && rt::output[0].error==5);
    put(slots,4,0x1000000u);
    base[0x5c9d578]=1;
    SetEnvironmentVariableW(L"V3PERF_POP_RUNTIME",nullptr);
    rt::prepare();
    assert(!rt::enabled);
    // References may cross a 64-entry boundary, including a partial last page.
    put(db,0x2c,67u);
    put(page,8,0x1000042u);
    put(slots,66*16+8,page);
    put(page,66*0x58+8,0x1000000u);
    put(slots,8,page+66*0x58);
    reads=0;
    assert(!pw::capture<counted>(base,state,r) && r.live==67 && r.tombstone==957);
    assert(reads==18+4+67);
    // Losing the state invalidates the whole batch. A bad sample alone does not.
    pw::recorded=0;
    put(logic,8,h);
    put(logic,0x120,static_cast<unsigned char*>(nullptr));
    const auto gen=v3::session_reset::generation();
    assert(!record_witness(logic,state,1,gen) && pw::rows[0].error==5);
    put(logic,0x120,state);
    put(logic,8,h+6);
    db[0x50]=0;
    assert(record_witness(logic,state,1,gen) && pw::rows[1].error==1);
    db[0x50]=1;
    assert(SetEnvironmentVariableW(L"V3PERF_POP_WITNESS",L"60258984,60259344,16,81,109"));
    assert(SetEnvironmentVariableW(L"V3PERF_POP_RUNTIME",L"1"));
    pw::prepare(base);
    rt::prepare();
    assert(rt::enabled);
    pw::recorded=0;
    put(logic,8,h);
    assert(!record_witness(logic,state,1,gen+1) && pw::recorded==3);
    for(unsigned i=0;i<3;++i) assert(pw::rows[i].error==5);
    pw::recorded=pw::rejected=pw::dropped=0;
    rt::cursor=rt::patched=rt::reduced=rt::reused=0;
    alignas(8) static unsigned char data[3][1024*0x58];
    std::memset(data,0xff,sizeof data);
    unsigned char* ptrs[110]{};
    const unsigned blocks[]={16,81,109};
    for(unsigned k=0;k<3;++k) {
        ptrs[blocks[k]]=data[k];
        put(data[k],8,k|0x1000000u);
        put(data[k],0x10,type[k%2]);
        put(data[k],0x40,60+k);
        put(slots,k*16+8,data[k]);
    }
    put(db,8,ptrs);
    put(db,0x14,110u);
    pw::Row triple[78]{};
    std::thread consumer([] {
        while(rt::cursor<78) {
            const auto end=pw::recorded.load(std::memory_order_acquire);
            rt::reduce(end);
            rt::reduce(end);
            std::this_thread::yield();
        }
    });
    for(unsigned i=0;i<26;++i) {
        put(logic,8,(i<13?h:60259344u)+6*(i%13));
        put(data[1],0x48,i);
        if(i==5) ptrs[109]=nullptr;
        if(i==6) ptrs[109]=data[2];
        execute();
        assert(pw::recorded==(i+1)*3);
        for(unsigned k=0;k<3;++k) {
            const auto s=3*i+k;
            auto& test=triple[s];
            test=pw::rows[s];
            assert(test.sequence==s && test.block==blocks[k] && test.hour==read<unsigned>(logic,8));
            if(i==5 && k==2) assert(test.error==1);
            else assert(!test.error && test.live==1 && !pw::capture(base,state,test));
        }
    }
    execute();
    assert(pw::recorded==78 && pw::rejected==1 && pw::dropped==3);
    consumer.join();
    assert(!std::memcmp(triple,rt::output,sizeof triple));
    assert(rt::reduced==77 && rt::reused==46 && rt::patched==24);
    SetEnvironmentVariableW(L"V3PERF_POP_WITNESS",nullptr);
    SetEnvironmentVariableW(L"V3PERF_POP_RUNTIME",nullptr);
    pw::config={};
    pw::recorded=0;
}
#endif
int main() {
    for(auto& site:sites) std::memcpy(base+site.rva,site.bytes,24);
#ifdef V3_PROFILE
    SetEnvironmentVariableW(L"V3PERF_POP_WITNESS",nullptr);
    SetEnvironmentVariableW(L"V3PERF_POP_RUNTIME",nullptr);
    SetEnvironmentVariableW(L"V3PERF_REGION_ORDER",nullptr);
    prepare(base,true);
    SetEnvironmentVariableW(L"V3PERF_REGION_ORDER",L"10");
    prepare(base,true);
    SetEnvironmentVariableW(L"V3PERF_REGION_ORDER",L"1");
#endif
    prepare(nullptr,true);
    prepare(base,false);
    for(auto& site:sites) for(int i=0;i<24;++i) {
        base[site.rva+i]^=1;
        prepare(base,true);
        assert(!creates && !enabled);
        base[site.rva+i]^=1;
    }
    abort_hook=true;
    prepare(base,true);
    assert(creates==1 && !enabled && !original && !image && !removes);
    abort_hook=false;
    missing_original=true;
    prepare(base,true);
    assert(creates==2 && !enabled && !original && !image && removes==1);
    missing_original=false;
    prepare(base,true);
    assert(creates==3 && enabled && original==native && image==base);
    auto& role=base[0x5c9d578];
    base[0x5c9d6db]=1;
    put(base,0x5c70d70,app);
    put(base,0x54658c8,2u);
    put(app,0x588,4ULL|(6ULL<<32));
    put(app,0x5d8,GetCurrentThreadId());
    put(app,0x5dc,1);
    put(app,0x608,logic);
    put(logic,0x120,state);
    put(logic,8,60258480u);
    logic[0x14e]=1;
    base[0x5c408cd]=1;
    put(state,0x4958,list);
    put(state,0x4960,64);
#ifdef V3_PROFILE
    unsigned serial[14]={40,30};
    serial[12]=39;serial[13]=7;
    put(base,0x5c70d8c,123456u);
    put(logic,0x108,serial);
    put(logic,0x110,14);
    put(logic,0x114,14);
    role=2;
    execute();
    assert(!tick_recorded && !tick_dropped);
    v3::formation_trace::enabled=1;
    swap_session=true;
    execute();
    swap_session=false;
    assert(!tick_recorded && !tick_dropped);
    execute();
    const auto& row=tick_counts[0];
    assert(tick_recorded==1 && !recorded && !row.sequence && row.generation==v3::session_reset::generation());
    assert(row.hour==60258480 && row.role==2 && row.tick==30 && row.command==40 && row.seed_count==123456);
    assert(row.fully_executed_commands==39 && row.fully_executed_non_ai_commands==7);
    role=1;
    ++serial[1];
    execute();
    assert(tick_recorded==2 && tick_counts[1].role==1 && tick_counts[1].sequence==1 && tick_counts[1].tick==31);
    put(logic,0x114,13);
    execute();
    put(logic,0x114,15);
    execute();
    put(logic,0x114,14);
    put(logic,0x108,static_cast<unsigned*>(nullptr));
    execute();
    assert(tick_recorded==2 && tick_dropped==3);
    put(logic,0x108,serial);
    witness_test();
    tick_recorded=4095;
    execute();
    execute();
    assert(tick_recorded==4096 && tick_counts[4095].sequence==4095 && tick_dropped==4);
    tick_recorded=0;
    v3::formation_trace::enabled=0;
#endif
    for(int i=0;i<32;++i) {
        put(regions[i],0x10,(i*11+3)%32);
        put(regions[i],0x14,900u-i);
    }
    // H 1878.10.28 actual relative order, synthetic scalar keys.
    const unsigned client[]={5,6,0,1,2,3,4,9,7,8,10,11,12,13,14,15};
    put(state,0x4964,16);
    role=2;
    for (int i=0;i<16;++i) list[i]=regions[i];
    execute();
    const void* first[16];
    std::copy_n(list,16,first);
    role=1;
    for (int i=0;i<16;++i) list[i]=regions[client[i]];
    execute();
    assert(std::equal(first,first+16,list));
    put(state,0x4964,6);
    std::array<int,6> perm={0,1,2,3,4,5};
    do {
        for (int i=0;i<6;++i) list[i]=regions[perm[i]];
        execute();
    } while(std::next_permutation(perm.begin(),perm.end()));

    pair();
    list[2]=regions[1];list[3]=regions[16];
    put(regions[16],0x10,read<int>(regions[0],0x10));
    put(state,0x4964,4);
    execute(false);
    assert(list[0]==regions[2] && list[1]==regions[0] && list[2]==regions[1] && list[3]==regions[16]);
    list[3]=nullptr;
    execute(false);
    assert(list[0]==regions[2] && !list[3]);
    pair();
    put(state,0x4960,1);
    execute(false);
    put(state,0x4960,64);
    assert(list[0]==regions[2]);
    dispatch(logic,logic+8,base+0x1478907);
    assert(list[0]==regions[2]);
    for (auto r:{3,255}) {role=r;execute(false);assert(list[0]==regions[2]);}
    role=0;
#ifdef V3_PROFILE
    execute(false);
    assert(list[0]==regions[2]);
    role=2;
#else
    execute();
    assert(list[0]==regions[0]);
    pair();
#endif
    base[0x5c9d6db]=0;
    execute(false);
    base[0x5c9d6db]=1;
    put(app,0x588,6ULL|(3ULL<<32));
    execute(false);
    put(app,0x588,4ULL|(6ULL<<32));
    ++v3::session_reset::active_hotjoins;
    execute(false);
    --v3::session_reset::active_hotjoins;
    const auto prior_role=role;
    swap_role=true;
    execute(false);
    swap_role=false;
    role=prior_role;
    put(app,0x608,static_cast<unsigned char*>(nullptr));
    execute(false);
    put(app,0x608,logic);
    put(logic,0x120,static_cast<unsigned char*>(nullptr));
    execute(false);
    put(logic,0x120,state);
    assert(list[0]==regions[2]);
    const auto prior_unowned=unowned.load();
    put(app,0x5d8,GetCurrentThreadId()+1);
    execute(false);
    put(app,0x5d8,GetCurrentThreadId());
    put(app,0x5dc,0);
    execute(false);
    put(app,0x5dc,1);
    put(base,0x54658c8,3u);
    execute(false);
    put(base,0x54658c8,2u);
    logic[0x14e]=0;
    execute(false);
    logic[0x14e]=1;
    base[0x5c408cd]=0;
    execute(false);
    base[0x5c408cd]=1;
    assert(list[0]==regions[2]);
    swap_session=true;
    execute(false);
    swap_session=false;
    throwing=true;
    try { execute(); assert(false); } catch (const std::runtime_error&) {}
    throwing=false;
    assert(list[0]==regions[2]);
    nested=true;
    dispatch(logic,logic+8,base+0x1478908);
    assert(list[0]==regions[2] && busy==1);
    execute();
    assert(list[0]==regions[0]);
    pair();
    put(state,0x4958,reinterpret_cast<const void**>(uintptr_t(1)));
    put(state,0x4964,0x7fffffff);
    replaced=true;
    execute();
    assert(list[0]==regions[0]);
    put(regions[2],0x10,-1);
    execute();
    assert(list[0]==regions[2]);
    char buf[256]{};
    assert(summary(buf,sizeof buf)>0 && std::strstr(buf,"enabled=1") && std::strstr(buf,"saved=0"));
    assert(unowned==prior_unowned+2 && rejected>=3 && batches>0 && moved>0);
}
