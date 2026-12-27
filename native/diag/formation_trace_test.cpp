#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "formation_trace.hpp"
#include <cassert>
#include <array>
#include <stdexcept>
using namespace v3::formation_trace;
static unsigned char base[0x5c9d579];
static unsigned char logic[16], writer[32], sink[64], mock_manager[0x4f0];
static unsigned creates{}, removes{}, abort_at{}, check_calls{}, token_calls{};
static bool alter{}, change_generation{}, should_throw{}, change_role{};
template<class T> static void put(unsigned char* p, unsigned n, T v) {std::memcpy(p+n,&v,sizeof v);}
extern "C" MH_STATUS WINAPI MH_CreateHook(LPVOID p,LPVOID,LPVOID*) {
    assert(p==base+hooks[creates].rva);
    if (++creates==abort_at) return MH_ERROR_UNSUPPORTED_FUNCTION;
    return MH_OK;
}
extern "C" MH_STATUS WINAPI MH_RemoveHook(LPVOID x) {
    assert(x==base+hooks[abort_at-2-removes].rva);
    ++removes;
    return MH_OK;
}
static uintptr_t WINAPI token(const void* w,u32 id) {
    assert(w==writer);
    ++token_calls;
    put(sink,0x38,(read<u32>(sink,0x38)+id)&0xffff);
    return 0x123456789abcdef0ULL;
}
static void emit(u32 id) {assert(on_token(writer,id)==0x123456789abcdef0ULL);}
static void value(u32 id,u32 val) {
    emit(id);emit(1);
    put(sink,0x3c,read<u32>(sink,0x3c)+val);
    emit(16);
}
static uintptr_t WINAPI cache_object(const void*, const void*) {
    value(0x3337,7);value(0x65b3,alter?4:3);
    if (should_throw) throw std::runtime_error("synthetic");
    return 31;
}
static uintptr_t WINAPI db_object(const void*,const void*) {
    value(0x2840,1);value(0x1b,2);value(0x56,3);return 41;
}
static uintptr_t WINAPI cache_manager(const void*,const void*) {
    emit(0x575e);emit(1);emit(1);emit(3);
    put(writer,0x10,4);assert(on_write<3>(nullptr,writer)==31);
    put(writer,0x10,2);emit(4);value(0x5a87,1);return 21;
}
static uintptr_t WINAPI manager(const void*,const void*) {
    emit(0x2f60);emit(1);emit(3);
    put(writer,0x10,2);assert(on_write<2>(nullptr,writer)==21);
    put(writer,0x10,1);emit(4);emit(0x5ab);emit(1);emit(3);
    put(writer,0x10,3);assert(on_write<4>(nullptr,writer)==41);
    put(writer,0x10,1);emit(4);value(0x3f13,0);
    if (read<int>(mock_manager, 0x4ec)) value(0x5df9, alter ? 1 : 2);
    return 11;
}
static u32 WINAPI check(const void* st,u32 id) {
    assert(st==logic);
    ++check_calls;
    if (id==54) {
        put(writer,0x10,1);put(sink,0x38,0u);put(sink,0x3c,0u);
        assert(on_write<1>(mock_manager,writer)==11);
        if (change_generation) ++v3::session_reset::g_session_gen;
        if (change_role) base[0x5c9d578]=1;
    }
    SetLastError(1234);
    return 0xfedcba98;
}
static void test_regions() {
    unsigned char a[24]{}, b[24]{}, self[0x4f0]{};
    const void* rows[]{a, b, a};
    put(a, 0x10, -3); put(a, 0x14, 7u);
    put(b, 0x10, 9); put(b, 0x14, 2u);
    put(self, 0x4e0, rows); put(self, 0x4e8, 3);
    capture_regions(self, false);
    assert(!regions.h.overflow && !regions.h.rows);
    put(self, 0x4ec, 3);
    capture_regions(self, true);
    assert(!regions.h.overflow && regions.h.rows==3 && regions.keys[0].rank==-3 &&
           regions.keys[1].key==2 && regions.keys[2].key==7);
    capture_regions(self, false); assert(regions.h.overflow);
    put(self, 0x4e8, 2); capture_regions(self, true); assert(regions.h.overflow);
    put(self, 0x4e8, 4097); put(self, 0x4ec, 4097);
    capture_regions(self, true); assert(regions.h.overflow);
    put(self, 0x4ec, -1); capture_regions(self, true); assert(regions.h.overflow);
    put(self, 0x4ec, 2); rows[1]=nullptr;
    capture_regions(self, true); assert(regions.h.overflow);
}

int main(){
    test_regions();
    auto* role=&base[0x5c9d578];
    for(auto& h:hooks) std::memcpy(base+h.rva,h.bytes,24);
    auto* bad=base+hooks[3].rva+23;
    prepare(base,false);
    assert(!creates);
    *bad^=1;
    prepare(base,true);
    assert(!creates&&failed==1);
    *bad^=1;
    for (abort_at=1;abort_at<=6;++abort_at) {
        creates=removes=0;
        prepare(base,true);
        assert(creates==abort_at&&removes==abort_at-1&&!enabled);
    }
    creates=removes=abort_at=0;
    failed=0;
    prepare(base,true);
    assert(creates==6&&enabled);
    put(writer,0,base+0x4b30dd0);put(writer,8,sink);
    put(sink,0,base+0x4b31610);
    original_check=check;
    original_token=token;
    original_write[1]=manager;original_write[2]=cache_manager;
    original_write[3]=cache_object;original_write[4]=db_object;
    auto run=[](u32 id=54){
        assert(on_check(logic,id)==0xfedcba98);
        assert(GetLastError()==1234 && !context && !active && !owner.test());
    };
    run();
    assert(!serial&&token_calls);
    *role=2;run(53);assert(!serial&&check_calls==2);
    auto tokens=token_calls;
    put(logic,8,60257904u);
    run();assert(saved==1&&batch.h.cached==1&&batch.h.database==1&&batch.h.rows==14);
    assert(token_calls==2*tokens&&batch.data[0].token==0&&batch.data[3].token==0x3337);
    *role=1;run();assert(saved==2);
    put(logic,8,60257976u);
    *role=2;run();assert(saved==3);
    *role=1;alter=true;run();assert(saved==4);
    assert(batch.data[4].token==0x65b3);
    assert(!save()); // CREATE_NEW must not overwrite evidence.
    *role=2;change_generation=true;run();change_generation=false;
    change_role=true;run();change_role=false;
    put(sink,0,base+1);run();put(sink,0,base+0x4b31610);
    assert(skipped==3);
    should_throw=true;
    try {run();assert(false);} catch (const std::runtime_error&) {}
    assert(!context&&!active&&!owner.test()&&saved==4);
    should_throw=false;
    assert(check_calls==10);
    unsigned char a[24]{}, b[24]{};
    const void* rows[]{a,b};
    put(a,0x10,-3); put(b,0x10,4);
    put(mock_manager,0x4e0,rows); put(mock_manager,0x4e8,2); put(mock_manager,0x4ec,2);
    put(logic,8,60258048u);
    alter=false; *role=2; run();
    assert(saved==5 && !regions.h.overflow && regions.h.rows==2 && regions.keys[0].rank==-3);
    rows[0]=b; rows[1]=a; *role=1; run();
    assert(saved==6 && !regions.h.overflow && regions.keys[0].rank==4);
    Context c{};Field field{};
    c.field=&field;batch.h.rows=65536;c.append(12);
    assert(batch.h.rows==65536&&batch.h.overflow==1);
    char buf[200];assert(summary(buf,sizeof buf)>0);std::puts(buf);
    std::puts("ok: all six rollback positions, 24th byte, scope, generations, role, sink, native result, last error, unwind, overflow, no overwrite");
}
