#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "region_order.hpp"
#include <algorithm>
#include <array>
#include <cassert>
#include <stdexcept>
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
int main() {
    for(auto& site:sites) std::memcpy(base+site.rva,site.bytes,24);
#ifdef V3_PROFILE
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
    assert(unowned==2 && rejected>=3 && batches>0 && moved>0);
}
