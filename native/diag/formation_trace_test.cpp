#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "formation_trace.hpp"
#include <cassert>
#include <array>
#include <stdexcept>
#include <thread>
using namespace v3::formation_trace;
static unsigned char base[0x5c9d579];
static unsigned char logic[0x128], writer[32], sink[64], mock_manager[0x4f0];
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
static unsigned char state[0x1600];
static auto* database=state+0x1590;
static unsigned mode{}, blocks{};
static bool WINAPI block(const void* db,const void* w,u32 index) {
    assert(db==database && w==writer);
    ++blocks;
    put(sink,0x38,0xabcd);put(sink,0x3c,index+1);
    return index!=1;
}
static u32 WINAPI check(const void* st,u32 id) {
    assert(st==logic);
    ++check_calls;
    if (id==6 && database[0x50]) {
        std::thread worker([]{assert(on_block(database,writer,2));});
        worker.join();
        if(mode!=1) assert(!on_block(database,writer,1));
        assert(on_block(database,writer,0));
        if(mode==2) assert(on_block(database,writer,0));
        if(mode==3) ++v3::session_reset::g_session_gen;
        if(mode==4) throw std::runtime_error("synthetic");
        if(mode==5) assert(on_block(database,writer,3));
        if(mode==6) put(logic,8,60258054u);
    }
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

static unsigned char slot_data[1024*0x58];
static unsigned char* pages[3]{nullptr, nullptr, slot_data};
static bool WINAPI object_block(const void* db,const void* w,u32 index) {
    const bool present=block(db,w,index);
    if(index!=2) return present;
    auto key=[](u32 token,u32 caller){
        if(object_context) assert(object_context->token(token,caller)==0x123456789abcdef0ULL);
        else emit(token);
    };
    put(writer,0x10,0);
    for(unsigned i: {2,5,8}) {
        if(i==5) {
            key(1,0xebb694);key(0x165,0xebb6a1);
        } else {
            key(1,0xebb624);emit(3);emit(16);
            put(writer,0x10,1);
            value(0x2fd5,1);
            emit(0x5afb);emit(1);emit(3);put(writer,0x10,2);
            value(0x5afa,alter && i==2 ? 4 : 3);
            put(writer,0x10,1);emit(4);emit(16);
            if (mode!=9) value(0x4eed,1);
            value(0x5d65,2);
            value(0x5af2,7);
            put(writer,0x10,0);key(4,0xebb6a1);
        }
        if(mode!=8) key(16,0xebb6ae);
    }
    return present;
}
static void test_objects() {
    assert(!object_hour);
    for(const auto* bad: {L"",L"0,0",L"6,-1",L"1,1",L"6,4096",L"6,0X",L"4294967296,1",L"6,",L" 6,0"})
        assert(!object_target(bad) && !object_hour);
    assert(SetEnvironmentVariableW(L"V3PERF_POP_OBJECT_TRACE",L"60259056,2"));
    creates=0;prepare(base,true);
    assert(!object_hour && object_failed==1 && !std::strcmp(object_reason,"signature"));
    std::memcpy(base+0xebb61f,"\xe8\x5c\xfb\xf8\x02",5);
    std::memcpy(base+0xebb68f,"\xe8\xec\xfa\xf8\x02",5);
    std::memcpy(base+0xebb69c,"\xe8\xdf\xfa\xf8\x02",5);
    std::memcpy(base+0xebb6a9,"\xe8\xd2\xfa\xf8\x02",5);
    creates=0;object_failed=0;object_reason="none";prepare(base,true);
    assert(object_hour==60259056 && object_block_index==2);
    SetEnvironmentVariableW(L"V3PERF_POP_OBJECT_TRACE",nullptr);
    std::memset(slot_data,0xff,sizeof slot_data);
    put(slot_data,2*0x58+8,0x1000802u);
    put(slot_data,5*0x58+8,0x3000fffu);
    put(slot_data,8*0x58+8,0x7000808u);
    put(database,8,pages);
    put(writer,0x10,0);original_block=object_block;
    auto run=[]{
        assert(on_check(logic,6)==0xfedcba98 && GetLastError()==1234);
        assert(!object_context && !object_active && !pop_db.load());
    };
    mode=0;alter=false;run();assert(!object_saved && !object_failed);
    put(logic,8,60259056u);run();
    assert(object_saved==1 && objects.h.rows==16 && !objects.h.error);
    assert(objects.h.endpoint==pops.data[2].endpoint);
    auto& a=objects.data;
    assert(a[0].slot==2 && !a[0].token && a[1].token==0x2fd5 && a[2].token==0x5afb);
    assert(a[5].token==0x5af2 && a[6].token==2 && a[7].slot==5 && a[7].token==1);
    assert(a[8].token==2 && a[9].slot==8 && a[15].endpoint==objects.h.endpoint);
    auto keys=objects.h.identity;auto first=a[1].endpoint;auto second=a[2].endpoint;
    alter=true;run();
    assert(object_saved==2 && objects.h.identity==keys && a[1].endpoint==first && a[2].endpoint!=second);
    put(slot_data,2*0x58+8,0x2000802u);run();
    assert(object_saved==3 && objects.h.identity!=keys);
    mode=8;run();assert(object_failed==1 && !std::strcmp(object_reason,"key"));
    mode=0;put(slot_data,12*0x58+8,1u);run();assert(object_failed==2 && !std::strcmp(object_reason,"slots"));
    put(slot_data,12*0x58+8,0xffffffffu);
    mode=9;run();assert(object_failed==3 && !std::strcmp(object_reason,"fields"));
    mode=2;run();assert(object_saved==3 && pops.h.error && !std::strcmp(object_reason,"parent"));
    mode=4;try{run();assert(false);}catch(const std::runtime_error&){}
    assert(!object_active && !object_context);
    mode=0;put(writer,0x10,1);run();
    assert(object_failed==5 && !std::strcmp(object_reason,"depth"));
    ObjectContext oc{{writer,sink},slot_data};
    objects.h={};objects.h.rows=32768;oc.add(2,0);
    assert(objects.h.rows==32768 && objects.h.error && !std::strcmp(object_reason,"overflow"));
}

int main(){
    SetEnvironmentVariableW(L"V3PERF_POP_OBJECT_TRACE",nullptr);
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
    for (abort_at=1;abort_at<=7;++abort_at) {
        creates=removes=0;
        prepare(base,true);
        assert(creates==abort_at&&removes==abort_at-1&&!enabled);
    }
    creates=removes=abort_at=0;
    failed=0;
    prepare(base,true);
    assert(creates==7&&enabled);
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
    original_block=block;
    put(logic,0x120,state); put(database,0,base+0x4711ff8);put(database,0x14,3u);
    database[0x50]=1;
    *role=0;run(6);assert(!pop_serial && blocks==3);
    *role=2;run(6);assert(pop_saved==1 && blocks==6 && pops.h.rows==3 && !pops.h.error);
    assert(pops.h.endpoint==0xfedcba98 && pops.data[0].endpoint==0xabcd0001 &&
           !pops.data[1].present && !pops.data[1].endpoint && pops.data[2].endpoint==0xabcd0003);
    for(mode=1;mode<=6;++mode) {
        if(mode==4) {
            try { run(6);assert(false); } catch (const std::runtime_error&) {}
            assert(!pop_db.load() && !pop_owner.test());
        } else {
            run(6);assert(pops.h.error && !pops.h.rows);
        }
    }
    mode=0;
    database[0x50]=0;run(6);assert(pops.h.error && !pops.h.parallel);
    database[0x50]=1;put(sink,0,base+1);run(6);assert(pops.h.error);
    put(sink,0,base+0x4b31610);put(database,0x14,4097u);run(6);assert(pops.h.error);
    put(database,0x14,3u);run(6);assert(pop_saved==2 && !pops.h.error);
    test_objects();
    char buf[300];assert(summary(buf,sizeof buf)>0);std::puts(buf);
    std::puts("ok: all seven rollback positions, 24th byte, scope, generations, role, sink, native result, last error, unwind, overflow, no overwrite");
}
