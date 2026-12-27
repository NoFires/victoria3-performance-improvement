#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "auto_resync.hpp"
#include <cassert>
#include <initializer_list>

using namespace v3::auto_resync;
static unsigned char base[0x5ca9010], app[0x610], owner[0x58], window[0xb0], pause_obj[0x28], mgr[0xd8];
template<class T> void put(unsigned char* p, unsigned offset, T value) {
    std::memcpy(p + offset, &value, sizeof(value));
}

void state_links() {
    unsigned char logic[0x128]{}, root[0x1ca0]{}, regions[48]{}, db[0x30]{}, slots[32]{};
    unsigned id=0x01000001;
    put(app,0x608,logic);
    put(logic,0x120,root);
    put(root,0x1c90,regions);
    put(root,0x1c98,2);
    put(root,0x1c9c,2);
    put(regions,24,&id);
    put(regions,32,1);
    put(regions,36,1);
    put(base,0x5c3fa90,db);
    put(db,0x20,slots);
    put(db,0x2c,2);
    put(slots,20,0x01000000);
    assert(!state_links_valid(base));
    put(slots,24,logic);
    assert(state_links_valid(base));
    put(base,0x5ca9008,logic);
    assert(!state_links_valid(base));
    put(base,0x5ca9008,nullptr);
    id=1;
    assert(!state_links_valid(base));
    id=0x01000002;
    assert(!state_links_valid(base));
    id=0x01000001;
    put(regions,36,2);
    assert(!state_links_valid(base));
    put(app,0x608,nullptr);
    put(base,0x5c3fa90,nullptr);
}

#ifdef V3_PROFILE
static void test_signal() {
    Signal event{};
    for (auto bad : {"", "0", "00000000000000000000000000000000",
                     "0123456789abcdef0123456789abcdeG","0123456789abcdef0123456789abcdef0"})
        assert(!event.bind(bad));
    assert(event.bind("0123456789abcdef0123456789abcdef"));
    std::uint32_t local[9]{}, remote[9]{};
    const char* names[9]{};
    names[7]="Pops";
    remote[7]=5;
    event.classify(local,9,remote,9,names,9);
    assert(!event.reason && event.mismatches==1);
    remote[8]=6;
    event.classify(local,9,remote,9,names,9);
    assert(event.reason==Signal::multiple && event.mismatches==2);
    remote[7]=0;
    event.classify(local,9,remote,9,names,9);
    assert(event.reason==Signal::other);
    remote[7]=5;remote[8]=0;
    names[7]="Countries";
    event.classify(local,9,remote,9,names,9);
    assert(event.reason==Signal::other);
    event.classify(local,8,remote,9,names,9);
    assert(event.reason==Signal::incomplete && !event.mismatches);
    event.classify(local,9,remote,9,names,8);
    assert(event.reason==Signal::incomplete);
    event.classify(nullptr,9,remote,9,names,9);
    assert(event.reason==Signal::incomplete);
}
#endif

int main() {
#ifdef V3_PROFILE
    test_signal();
#endif
    for (const auto& s : sites) std::memcpy(base + s.rva, s.bytes, 24);
    assert(verified(base));
    for (const auto& s : sites) {
        base[s.rva+23] ^= 1;
        assert(!verified(base));
        base[s.rva+23] ^= 1;
    }
    put(base,0x5c70d70,app);
    state_links();
    put(base,0x5c70d28,pause_obj);
    put(base,0x5c45ae8,mgr);
    put(base,0x5c9d6d0,1);
    put(base,0x5c9d6d4,1);
    base[0x5c9d578]=2;
    base[0x54658c8]=base[0x5c408cd]=base[0x5c88119]=base[0x5c9d6db]=1;
    put(app,0x5d8,GetCurrentThreadId());
    app[0x5dc]=1;
    app[0x588]=4;
    app[0x58c]=6;
    pause_obj[0x20]=mgr[0xd0]=1;
    put(owner,0,base+0x4884590);
    put(owner,0x50,app);
    put(owner,0x38,window);
    owner[8]=2;
    put(window,0,base+0x4a0aba8);
    put(window,0x90,owner);
    put(window,0x98,window);
    window[0xa0]=window[0xa4]=1;
    assert(current_window(base,owner)==window);
    mgr[0xd1]=1;  // Paused host after the first dump, before any resync.
    assert(current_window(base,owner)==window);
    for (auto* field : {base+0x5c9d578,base+0x5c9d6d0,base+0x5c9d6d4,base+0x54658c8,
                        base+0x5c408cd,base+0x5c88119,base+0x5c9d6db,pause_obj+0x20,mgr+0xd0,
                        app+0x588,app+0x5dc,owner+8,window+0xa0,window+0xa4}) {
        auto old = *field;
        *field = 0;
        assert(!current_window(base,owner));
        *field = old;
    }
    put(app,0x5d8,GetCurrentThreadId()+1);
    assert(!current_window(base,owner));
    put(app,0x5d8,GetCurrentThreadId());
    put(window,0x90,app);
    assert(!current_window(base,owner));
    put(window,0x90,owner);
    base[0x5c9d578]=1;
    assert(!current_window(base,owner));
    base[0x5c9d578]=2;
    put(owner,0x38,nullptr);
    assert(!current_window(base,owner));
    Request request;
    assert(!request.take());
    request.arm(7);
    request.arm(8);
    assert(request.take() == 7);
    request.arm(8);
    assert(!request.take());
}
