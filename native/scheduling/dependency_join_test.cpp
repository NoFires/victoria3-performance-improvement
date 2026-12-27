#include "dependency_join.cpp"
#include <cassert>
#include <cstdio>

MH_STATUS WINAPI MH_CreateHook(void*, void*, void**) { return MH_ERROR_NOT_INITIALIZED; }

namespace {
using namespace v3::dependency_join;
struct Task {
    Byte padding[0x60]{};
    unsigned state{};
};
struct Handle {
    Byte* methods;
    Byte padding[16]{};
    Task* task;
};
struct List {
    Byte* type;
    Handle** items;
    int capacity, count;
    Byte* ptr() { return reinterpret_cast<Byte*>(this); }
};
static_assert(offsetof(Task, state) == 0x60 && offsetof(Handle, task) == 0x18 &&
              offsetof(List, count) == 0x14);
int native, released, claims;
Byte* last;
Task* finish_a;

void WINAPI fallback(Byte*) { ++native; }
void WINAPI release(Byte* items) {
    ++released;
    last = items;
}
bool WINAPI take(Byte* h) {
    auto* task = reinterpret_cast<Handle*>(h)->task;
    unsigned expected = 0;
    if (!__atomic_compare_exchange_n(&task->state, &expected, 1, false,
                                     __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return false;
    ++claims;
    if (finish_a) finish_a->state = 2;
    task->state = 2;
    return true;
}
} // namespace

int main() {
    using namespace v3::dependency_join;
    // Only the single-player flag needs committed memory in the synthetic image.
    image = static_cast<Byte*>(VirtualAlloc(nullptr, 0x5ca0000, MEM_RESERVE, PAGE_NOACCESS));
    assert(image && VirtualAlloc(image + 0x5c9d578, 1, MEM_COMMIT, PAGE_READWRITE));
    join = fallback;
    clear = release;
    claim = take;
    auto* methods = image + 0x46be910;
    auto* site = image + 0x147f8c9;
    Task tasks[5]{};
    Handle handles[] = {{methods, {}, tasks}, {methods, {}, tasks + 1},
                        {methods, {}, tasks + 2}, {methods, {}, tasks + 3},
                        {methods, {}, tasks + 4}, {methods, {}, nullptr}};
    Handle* list[]{handles, handles + 1, handles + 2, handles + 3, handles + 4, handles + 5};
    List a{image + 0x4754c30, list, 2, 2}, b{image + 0x4746d48, list + 2, 4, 4};
    const auto split_site = image + 0x147fd95;
    {
        Batch unexpected(split_site + 1);
        assert(!unexpected.valid());
    }
    Batch batch(split_site);
    assert(batch.valid());
    batch.second = b.ptr();
    try {
        Batch nested(split_site);
        assert(!nested.valid());
        Batch deep(split_site);
        assert(!deep.valid());
        throw 1;
    } catch (int) {
        assert(active == &batch && active->second == b.ptr());
    }
    tasks[0].state = 1;
    tasks[1].state = 3;
    tasks[3].state = 1;
    finish_a = tasks;
    join_at(a.ptr(), site);
    assert(claims == 1 && tasks[4].state == 2 && !tasks[2].state && tasks[3].state == 1);
    assert(last == a.ptr() + 8 && released == 1 && native == 0 && !batch.second);
    join_at(b.ptr(), site + 8);
    assert(native == 1 && released == 1);
    tasks[2].state = 2;
    tasks[3].state = 3;
    join_at(b.ptr(), site + 8);
    assert(last == b.ptr() + 8 && released == 2);
    unsigned long long counts[4]{};
    stats(counts);
    assert(counts[0] == 1 && counts[1] == 1 && counts[2] == 2 && counts[3] == 6);

    // Claim primary work first. Once the front group is complete B stays untouched.
    finish_a = nullptr;
    tasks[0].state = tasks[2].state = 0;
    batch.second = b.ptr();
    join_at(a.ptr(), site);
    assert(claims == 2 && tasks[0].state == 2 && tasks[2].state == 0 && released == 3);
    batch.second = b.ptr();
    tasks[0].state = 1;
    join_at(a.ptr(), site + 1);
    image[0x5c9d578] = 1;
    join_at(a.ptr(), site);
    image[0x5c9d578] = 2;
    join_at(a.ptr(), site);
    image[0x5c9d578] = 0;
    ++v3::session_reset::g_session_gen;
    join_at(a.ptr(), site);
    assert(native == 5 && claims == 2 && released == 3 && !tasks[2].state);

    tasks[0].state = 2;
    handles[1].methods = nullptr;
    join_at(a.ptr(), site);
    handles[1].methods = methods;
    a.count = 66;
    join_at(a.ptr(), site);
    a.count = -1;
    join_at(a.ptr(), site);
    a.count = 3;
    join_at(a.ptr(), site);
    assert(native == 9 && released == 3);
    // A worker wins the original claim CAS after our ready check.
    a.count = 2;
    Group first, second;
    assert(first.bind(a.ptr(), methods) && second.bind(b.ptr(), methods));
    tasks[0].state = 1;
    const auto lost = assist(first, second, [&](Byte* h) {
        tasks[2].state = 1;
        return take(h);
    }, [] { return true; });
    assert(!lost && claims == 2 && tasks[2].state == 1);
    tasks[1].state = tasks[2].state = 0;
    const auto changed = assist(first, second, [&](Byte* h) {
        ++v3::session_reset::g_session_gen;
        return take(h);
    }, [gen = v3::session_reset::generation()] { return gen == v3::session_reset::generation(); });
    assert(!changed && claims == 3 && !tasks[2].state);
    assert(VirtualFree(image, 0, MEM_RELEASE));
    std::puts("PASS published sibling work, terminal groups, CAS loss, role, generation and fallback");
}
