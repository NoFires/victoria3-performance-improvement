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
static unsigned calls,creates;
static bool abort_hook, swap_session, throwing, nested, replaced;
template<class T> static void put(unsigned char* p,unsigned off,T value) {
    std::memcpy(p+off,&value,sizeof value);
}
extern "C" MH_STATUS WINAPI MH_CreateHook(LPVOID addr,LPVOID,LPVOID*) {
    assert(addr==base+rva);
    ++creates;
    return abort_hook ? MH_ERROR_UNSUPPORTED_FUNCTION : MH_OK;
}

static uintptr_t WINAPI native(void* self,void* date) {
    assert(self==logic && date==logic+8);
    ++calls;
    if (throwing) throw std::runtime_error("native failure");
    if (swap_session) ++v3::session_reset::g_session_gen;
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
    SetEnvironmentVariableW(L"V3PERF_REGION_ORDER",nullptr);
    prepare(base,true);
    SetEnvironmentVariableW(L"V3PERF_REGION_ORDER",L"10");
    prepare(base,true);
    SetEnvironmentVariableW(L"V3PERF_REGION_ORDER",L"1");
    prepare(base,false);
    for(auto& site:sites) for(int i=0;i<24;++i) {
        base[site.rva+i]^=1;
        prepare(base,true);
        assert(!creates && !enabled);
        base[site.rva+i]^=1;
    }
    abort_hook=true;
    prepare(base,true);
    assert(creates==1 && !enabled);
    abort_hook=false;
    prepare(base,true);
    assert(creates==2 && enabled);
    original=native;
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
    for (auto r:{0,3}) {role=r;execute(false);assert(list[0]==regions[2]);}
    role=2;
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
}
