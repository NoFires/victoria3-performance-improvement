#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <MinHook.h>
#include <cassert>
#include <cstring>
#include <iterator>
#include "join_deflate.hpp"

namespace jd = v3::join_deflate;
namespace {
unsigned char image[0x3ba8dd0 + 24]{};
size_t created{}, removed{}, fail_at{};
}

MH_STATUS WINAPI MH_CreateHook(void* target, void* detour, void** orig) {
    assert(created < std::size(jd::hooks) && target == image + jd::hooks[created].rva);
    if (created == fail_at) return MH_ERROR_UNSUPPORTED_FUNCTION;
    *orig = detour;
    ++created;
    return MH_OK;
}

MH_STATUS WINAPI MH_RemoveHook(void* target) {
    assert(removed < created && target == image + jd::hooks[removed].rva);
    ++removed;
    return MH_OK;
}

static void test_nested_save() {
    jd::Scope slot{};
    {
        jd::Restore outer(slot);
        assert(outer.can_save(image, 2) && !outer.can_save(nullptr, 2) && !outer.can_save(image, 1));
        slot = {image, nullptr, 7};
        {
            jd::Restore second(slot);
            assert(!second.can_save(image, 2) && !slot.owner);
            try {
                jd::Restore third(slot);
                assert(!third.can_save(image + 1, 2) && !slot.owner);
                assert(!slot.pack(image, image + 1, 0x2de3770));
                throw 1;
            } catch (int) {}
            assert(slot.suspended && !slot.owner);
        }
        assert(slot.owner == image && slot.session == 7 && !slot.suspended);
        assert(slot.pack(image, image + 1, 0x2de3770));
        assert(slot.check(image + 1, 2, 8, 8, 9, true) == jd::Gate::generation);
    }
    jd::Restore fresh(slot);
    assert(fresh.can_save(image + 1, 2));
}

static void test_command_scope() {
    using namespace v3::session_reset;
    constexpr uint64_t gen = 6, tid = 123;
    auto& slot = history[gen % history_size];
    slot = (gen << 40) | (tid << 8) | 'H';
    assert(!jd::on_command_thread(gen, tid));
    active_hotjoins = 1;
    assert(jd::on_command_thread(gen, tid));
    assert(!jd::on_command_thread(gen, tid + 1) && !jd::on_command_thread(gen, 0));
    assert(!jd::on_command_thread(gen + history_size, tid) && !jd::on_command_thread(max_recorded_gen + 1, tid));
    active_hotjoins = 2;
    assert(!jd::on_command_thread(gen, tid));
    active_hotjoins = 1;
    slot = (gen << 40) | (tid << 8) | 'h';
    assert(!jd::on_command_thread(gen, tid));
    active_hotjoins = 0;
    slot = 0;
}

static void test_crossed_save_stays_stale() {
    auto* input = image + 1;
    jd::Scope outer{image, nullptr, 5, 0, 2};
    outer.serial = jd::Serial::complete;
    outer.out_id = reinterpret_cast<uintptr_t>(input) + 0x70;
    assert(outer.pack(image, input, 0x2de3770));
    outer.pack_gen = 6;
    outer.pack_role = 2;
    // Fresh ZIP eligibility must never authorize an old Save for key lookup.
    assert(outer.check(input, 2, 6, 8, 9, true) == jd::Gate::generation);
    assert(outer.check(input, 2, 5 + (1ULL << 32), 8, 9, true) == jd::Gate::generation);
    assert(outer.check(input, 1, 6, 8, 9, true) == jd::Gate::role);
    assert(outer.check(image, 2, 6, 8, 9, true) == jd::Gate::scope);
    {
        jd::Restore inner(outer);
        assert(!outer.out_id && outer.serial == jd::Serial::empty && !inner.can_save(image, 2));
    }
    assert(outer.session == 5 && outer.pack_gen == 6);
}

int main() {
    test_command_scope();
    test_nested_save();
    test_crossed_save_stays_stale();
    jd::Stage stage;
    auto sample = stage.snapshot();
    assert(!sample.calls && !sample.failed && !sample.begin && !sample.end);
    stage.record(10, 30);
    stage.record(40, 45, false);
    stage.record(50, 70);
    sample = stage.snapshot();
    assert(sample.calls == 3 && sample.failed == 1 && sample.begin == 10 && sample.end == 30);
    stage.record(80, 130, false);
    stage.record(0, 999);
    stage.record(200, 199);
    sample = stage.snapshot();
    assert(sample.calls == 6 && sample.failed == 2 && sample.lost == 2);
    assert(sample.begin == 80 && sample.end == 130);
    stage.busy.test_and_set();
    stage.record(300, 400, false);
    sample = stage.snapshot();
    assert(sample.calls == 7 && sample.failed == 3 && sample.lost == 3);
    assert(!sample.begin && !sample.end && stage.busy.test());
    stage.busy.clear();
    sample = stage.snapshot();
    assert(sample.begin == 80 && sample.end == 130);

    auto* input = image + 1;
    jd::Scope s{image, nullptr, 7};
    assert(!s.pack(input, input, 0x2de3770));
    assert(!s.pack(image, input, 0x2de3771));
    assert(!s.pack(image, nullptr, 0x2de3770));
    using jd::Gate;
    static_assert(jd::zip_site(0x2de3adf));
    static_assert(!jd::zip_site(0x2de3ade) && !jd::zip_site(0x2de3ae0));
    assert(s.check(input, 2, 7, 8, 9, true) == Gate::scope);
    assert(s.pack(image, input, 0x2de3770));
    assert(!s.pack(image, input, 0x2de3770));
    assert(s.check(input, 2, 7, 8, 9, true) == Gate::accept);
    assert(s.check(image, 2, 7, 8, 9, true) == Gate::scope);
    assert(s.check(input, 0, 7, 8, 9, true) == Gate::role);
    assert(s.check(input, 1, 7, 8, 9, true) == Gate::role);
    assert(s.check(input, 2, 8, 8, 9, true) == Gate::generation);
    assert(s.check(input, 2, 7, 0, 9, true) == Gate::args);
    assert(s.check(input, 2, 7, 8, 1, true) == Gate::args);
    assert(s.check(input, 2, 7, 8, 9, false) == Gate::args);

    // Local member from a level-1 ZIP of "gamedata" repeated 32 times, with a 4-byte extra field.
    unsigned char member[] =
        "\x50\x4b\x03\x04\x14\x00\x00\x00\x08\x00\x00\x00\x9a\x5d"
        "\xb4\x6c\x78\xfd\x0d\x00\x00\x00\x00\x01\x00\x00\x0b\x00\x04\x00"
        "join_save_9\xfe\xca\x00\x00\x4b\x4f\xcc\x4d\x4d\x49\x2c\x49\x4c\x1f\xa1\x34\x00";
    constexpr int size = sizeof(member) - 1;
    assert(jd::deflate_size(member, size, 256) == 13);
    assert(!jd::deflate_size(nullptr, size, 256));
    assert(!jd::deflate_size(member, size, 255));
    for (int n = 0; n < size; ++n) assert(!jd::deflate_size(member, n, 256));
    assert(!jd::deflate_size(member, size + 1, 256));
    for (auto i : {0, 6, 8, 18, 22, 26, 28}) {
        member[i] ^= 1;
        assert(!jd::deflate_size(member, size, 256));
        member[i] ^= 1;
    }
    std::memset(member + 18, 0xff, 4);
    assert(!jd::deflate_size(member, size, 256));

    const jd::Key key{7, 150, 123, 456, {}};
    auto copy = key;
    assert(copy == key);
    for (auto field : {&jd::Key::length, &jd::Key::checksum}) {
        ++(copy.*field);
        assert(copy != key);
        copy = key;
    }
    ++copy.date;
    assert(copy != key);
    copy = key;
    ++copy.session;
    assert(copy != key);
    copy = key;
    ++copy.sha256.back();
    assert(copy != key);

    assert(!jd::prepare(nullptr));
    for (auto& h : jd::hooks) std::memcpy(image + h.rva, h.bytes, 24);
    assert(!jd::prepare(image) && !created);
    std::memcpy(image + 0x2de376b, "\xe8\x00\x01\x00\x00", 5);
    std::memcpy(image + 0x2de3ada, "\xe8\xf1\x52\xdc\x00", 5);
    assert(!jd::prepare(image) && !created);
    for (auto& h : jd::fresh_sites) std::memcpy(image + h.rva, h.bytes, 24);
    for (auto& h : jd::travel_sites) std::memcpy(image + h.rva, h.bytes, 24);
    for (auto& h : jd::h_sites) std::memcpy(image + h.rva, h.bytes, 24);
    for (auto& h : jd::travel_sites) {
        image[h.rva + 23] ^= 1;
        assert(!jd::prepare(image) && !created);
        image[h.rva + 23] ^= 1;
    }
    for (auto& h : jd::h_sites) {
        image[h.rva + 23] ^= 1;
        assert(!jd::prepare(image) && !created);
        image[h.rva + 23] ^= 1;
    }
    for (auto& h : jd::fresh_sites) {
        image[h.rva + 23] ^= 1;
        assert(!jd::prepare(image) && !created);
        image[h.rva + 23] ^= 1;
    }
    for (auto& h : jd::hooks) {
        image[h.rva + 23] ^= 1;
        assert(!jd::prepare(image) && !created);
        image[h.rva + 23] ^= 1;
    }
    for (fail_at = 0; fail_at < std::size(jd::hooks); ++fail_at) {
        assert(!jd::prepare(image) && removed == fail_at && created == removed);
        created = removed = 0;
    }
    assert(jd::prepare(image) && created == std::size(jd::hooks));
    const auto stats = jd::stats();
    assert(!stats.fast && !stats.fresh && !stats.fast_qpc && !stats.fallback_qpc);
    assert(!stats.zip_valid && !stats.raw_bytes && !stats.deflate_bytes);
    assert(!stats.save.calls && !stats.pack.calls && !stats.zip.calls && !stats.sha.calls);
}
