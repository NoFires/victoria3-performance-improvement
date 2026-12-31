#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "formation_trace.hpp"
#include <cassert>
#include <array>
#include <barrier>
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
struct Times {
    unsigned r{},p{},f{},o{},l{};
    unsigned long long gen{};
    double cp{},wp{},cf{},wf{};
};
static Times timing(u32 role,unsigned n6,unsigned n54) {
    char line[640]{};
    auto size=summary(line,sizeof line);
    assert(size==std::strlen(line));
    const auto* t=std::strstr(line,"[diag_check_time] ");
    assert(t);
    Times v{};
    assert(std::sscanf(t,"[diag_check_time] role=%u gen=%llu n6=%u check6_ms=%lf write6_ms=%lf "
                         "n54=%u check54_ms=%lf write54_ms=%lf overlap=%u lost=%u",
                       &v.r,&v.gen,&v.p,&v.cp,&v.wp,&v.f,&v.cf,&v.wf,&v.o,&v.l)==10);
    assert(v.r==role && v.gen==(role ? v3::session_reset::generation() : 0));
    assert(n6==v.p && n54==v.f);
    assert(v.cp>=0 && v.wp>=0 && v.cf>=0 && v.wf>=0);
    return v;
}
static u32 WINAPI overlap_check(const void* st,u32 id) {
    ++check_calls;
    if (id==54) {
        auto inner=[=]{assert(on_check(st,6)==6 && GetLastError()==5678);};
        if (mode==1) inner();
        if (mode==2) std::thread(inner).join();
        assert(active==formation_bit);
        if (mode==3) throw std::runtime_error("overlap");
    } else {
        put(writer,0x10,0);
        assert(on_block(database,writer,2));
    }
    SetLastError(5678);
    return id;
}
static void test_timing(Block detail) {
    ++v3::session_reset::g_session_gen;
    put(logic,8,60259128u);
    mode=0;
    const auto calls=check_calls;
    assert(on_check(logic,6)==0xfedcba98 && GetLastError()==1234);
    assert(on_check(logic,54)==0xfedcba98 && GetLastError()==1234);
    auto before=timing(2,1,1);
    assert(before.cp>0 && before.wp>0 && before.cf>0 && before.wf>0);
    char short_buf[202]{};
    const auto used=summary(short_buf,sizeof short_buf);
    assert(used==std::strlen(short_buf) && std::strstr(short_buf,"[diag_pop_objects]"));
    assert(!std::strstr(short_buf,"[diag_check_time]"));
    put(logic,8,object_hour);
    original_block=detail;
    original_check=overlap_check;
    for(mode=1;mode<=2;++mode) {
        assert(on_check(logic,54)==54 && GetLastError()==5678);
        assert(object_claimed && !active && !object_context);
        const auto after=timing(2,1,1);
        assert(after.o==before.o+mode && after.l==before.l+mode*2);
        assert(before.cp==after.cp && before.cf==after.cf && before.wp==after.wp && before.wf==after.wf);
    }
    try {on_check(logic,54);assert(false);} catch (const std::runtime_error&) {}
    assert(timing(2,1,1).l==before.l+5);
    mode=0;
    assert(on_check(logic,54)==54 && GetLastError()==5678);
    assert(timing(2,1,2).wf==before.wf);
    assert(check_calls==calls+8 && !context && !active && !pop_db.load());
}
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
        if(object_context) {
            if (original_check==overlap_check) assert(active==(formation_bit|object_bit));
            assert(trace_token(writer,token,active.load(),base+caller)==0x123456789abcdef0ULL);
        }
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
// Three native jobs overlap; the first job leaves the hook before the others
// emit their keys. Each job owns its own writer and its own VPO1 destination.
static std::barrier ready(3), first_done(3);
static uintptr_t WINAPI parallel_token(const void* w,u32 id) {
    auto* s=read<unsigned char*>(w,8);
    put(s,0x38,read<u32>(s,0x38)+id);
    return 1;
}
static bool WINAPI parallel_block(const void*,const void* w,u32 index) {
    ready.arrive_and_wait();
    if(index) first_done.arrive_and_wait();
    auto key=[&](u32 id,unsigned caller) {
        assert(trace_token(w,id,active.load(),base+caller)==1);
    };
    key(1,0xebb694);
    key(0x165,0xebb6a1);
    key(16,0xebb6ae);
    return true;
}
static u32 WINAPI parallel_check(const void*,u32 id) {
    assert(id==6);
    auto work=[](unsigned index) {
        unsigned char w[32]{},s[64]{};
        put(w,0,base+0x4b30dd0); put(w,8,s);
        put(s,0,base+0x4b31610); put(s,0x3c,index+11);
        assert(on_block(database,w,index));
        assert(!object_context);
        if(!index) first_done.arrive_and_wait();
    };
    std::thread a(work,1), b(work,2);
    work(0);
    a.join(); b.join();
    SetLastError(992);
    return 938;
}
static void test_parallel_objects() {
    assert(object_target(L"60259056,16,81,109"));
    assert(object_target(L"60259056,0,1,2"));
    assert(capture_frame(127,object_hour-6));
    assert(!capture_frame(128,object_hour-6));
    assert(capture_frame(128,object_hour));
    assert(!capture_frame(129,object_hour));
    put(logic,8,object_hour);
    std::memset(slot_data,0xff,sizeof slot_data);
    put(slot_data,5*0x58+8,0x3000fffu);
    pages[0]=pages[1]=slot_data;
    original_check=parallel_check;
    original_block=parallel_block;
    original_token=parallel_token;
    for(unsigned role : {2u,1u}) {
        base[0x5c9d578]=role;
        pop_serial=128;
        object_saved=object_failed=0;
        object_reason="none";
        assert(on_check(logic,6)==938 && GetLastError()==992);
        assert(!active && !object_context && pop_serial==129 && object_saved==3 && !object_failed);
        for(unsigned i=0;i<3;++i) {
            wchar_t path[MAX_PATH];
            std::swprintf(path,MAX_PATH,L"%ls\\objects-%u-%04u-%04u.bin",directory,role,pop_serial.load(),i);
            auto file=_wfopen(path,L"rb");
            ObjectHeader o{};
            ObjectRow rows[2]{};
            assert(file && std::fread(&o,sizeof o,1,file)==1 && std::fread(rows,sizeof rows,1,file)==1);
            assert(std::fgetc(file)==EOF && !std::fclose(file));
            assert(o.magic==0x314f5056 && o.role==role && o.generation==pops.h.generation);
            assert(o.block==i && o.rows==2 && o.hour==object_hour && !o.error && o.sequence==pop_serial);
            assert(o.endpoint==pops.data[i].endpoint && (o.endpoint&0xffff)==i+11);
            assert(rows[0].slot==5 && rows[0].token==1 && rows[1].token==2 && rows[1].endpoint==o.endpoint);
        }
    }
}
static void test_objects() {
    auto& objects=object_frames[0];
    assert(!object_hour);
    for(const auto* bad: {L"",L"0,0",L"6,-1",L"1,1",L"6,4096",L"6,0X",L"4294967296,1",L"6,",L" 6,0"})
        assert(!object_target(bad) && !object_hour);
    for(const auto* bad: {L"6,1,2",L"6,1,2,3,4",L"6,1,1,2",L"6,1,3,2",L"6,1,2,4096",L"6,1,2,"})
        assert(!object_target(bad) && !object_hour);
    assert(SetEnvironmentVariableW(L"V3PERF_POP_OBJECT_TRACE",L"60259056,2"));
    creates=0;prepare(base,true);
    assert(!object_hour && object_failed==1 && !std::strcmp(object_reason,"signature"));
    std::memcpy(base+0xebb61f,"\xe8\x5c\xfb\xf8\x02",5);
    std::memcpy(base+0xebb68f,"\xe8\xec\xfa\xf8\x02",5);
    std::memcpy(base+0xebb69c,"\xe8\xdf\xfa\xf8\x02",5);
    std::memcpy(base+0xebb6a9,"\xe8\xd2\xfa\xf8\x02",5);
    creates=0;object_failed=0;object_reason="none";prepare(base,true);
    assert(object_hour==60259056 && object_count==1 && object_blocks[0]==2);
    SetEnvironmentVariableW(L"V3PERF_POP_OBJECT_TRACE",nullptr);
    std::memset(slot_data,0xff,sizeof slot_data);
    put(slot_data,2*0x58+8,0x1000802u);
    put(slot_data,5*0x58+8,0x3000fffu);
    put(slot_data,8*0x58+8,0x7000808u);
    put(database,8,pages);
    put(writer,0x10,0);original_block=object_block;
    auto run=[]{
        assert(on_check(logic,6)==0xfedcba98 && GetLastError()==1234);
        assert(!object_context && !active && !pop_db.load());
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
    assert(!active && !object_context);
    mode=0;put(writer,0x10,1);run();
    assert(object_failed==5 && !std::strcmp(object_reason,"depth"));
    ObjectContext oc{{writer,sink},slot_data,objects};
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
    auto empty=timing(0,0,0);
    assert(!empty.cp && !empty.wp && !empty.cf && !empty.wf && !empty.o && !empty.l);
    auto tokens=token_calls;
    put(logic,8,60257904u);
    run();assert(saved==1&&batch.h.cached==1&&batch.h.database==1&&batch.h.rows==14);
    timing(2,0,1);
    assert(token_calls==2*tokens&&batch.data[0].token==0&&batch.data[3].token==0x3337);
    *role=1;run();assert(saved==2);
    timing(1,0,1);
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
    assert(timing(1,0,1).l==3); // Generation, role and exception all discard their timing.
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
    original_block=block;
    test_timing(object_block);
    test_parallel_objects();
    char buf[640];assert(summary(buf,sizeof buf)>0);std::puts(buf);
    std::puts("ok: all seven rollback positions, 24th byte, scope, generations, role, sink, native result, last error, unwind, overflow, no overwrite");
}
