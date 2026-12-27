#include "employment_candidates.hpp"
#include "employment_runtime.hpp"

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <random>
#include <span>
#include <utility>
#include <vector>

namespace {

struct Pop { std::uint32_t workplace; };
struct Building { std::uint32_t id; };
struct Person {
    const Pop* pop;
    unsigned type;
    std::uint64_t value;
};
struct Job {
    const Building* owner;
    unsigned type;
    std::int64_t current, target;
};
using Candidates = v3::employment_candidates::Candidates<Person, Job>;
using People = std::span<Person* const>;
using Jobs = std::span<Job* const>;

struct Trace {
    std::vector<Job*> order;
    std::vector<std::pair<Job*, Person*>> matches;
    unsigned visits{}, calls{};

    void operator()(People people, Jobs jobs) {
        ++calls;
        for (auto* j : jobs) {
            order.push_back(j);
            if (!j->current || j->current <= j->target) continue;
            for (auto* p : people) {
                ++visits;
                if (p->pop->workplace != j->owner->id) continue;
                matches.emplace_back(j, p);
                // Stand-in for order-sensitive updates, allowing a substitute profession.
                if (p->type == j->type || p->type == 0)
                    p->value = p->value * 31 + j->type + 1;
            }
        }
    }
};

unsigned check(Candidates& filter, People people, Jobs jobs) {
    Trace ref, got;
    for (auto* p : people) p->value = 0;
    ref(people, jobs);
    std::vector<std::uint64_t> expected;
    for (auto* p : people) expected.push_back(p->value);
    for (auto* p : people) p->value = 0;
    assert(filter.grouped(people, jobs, got));
    assert(ref.order == got.order && ref.matches == got.matches && got.visits <= ref.visits);
    for (std::size_t i = 0; i < people.size(); ++i) assert(people[i]->value == expected[i]);
    return got.visits;
}

void boundaries(Candidates& filter) {
    // Same low 24 bits and same bucket (79), different full workplace IDs.
    Pop p{1}, other{0x89000001}, missing{UINT32_MAX};
    Person a{&p, 0, 0}, b{&other, 2, 0}, c{&missing, 0, 0};
    Building owner{1}, absent{UINT32_MAX};
    Job active{&owner, 2, 1, -2}, idle{nullptr, 1, 0, -1}, full{nullptr, 0, 3, 3};
    std::vector<Person*> people(8193, &c);
    std::vector<Job*> jobs(513, &active);
    people[0] = &a;
    people[1] = &b;
    People rows = People(people).first(513);
    Jobs six = Jobs(jobs).first(6);
    Trace untouched;
    assert(!filter.grouped(rows.first(512), six, untouched));
    assert(!filter.grouped(people, six, untouched));
    assert(!filter.grouped(rows, six.first(5), untouched));
    assert(!filter.grouped(rows, jobs, untouched));
    jobs[5] = &idle;
    assert(!filter.grouped(rows, six, untouched));
    jobs[5] = &active;
    jobs[511] = nullptr;
    assert(!filter.grouped(rows, Jobs(jobs).first(512), untouched));
    jobs[511] = &active;
    people[512] = nullptr;
    assert(!filter.grouped(rows, six, untouched));
    people[512] = &c;
    c.pop = nullptr;
    assert(!filter.grouped(rows, six, untouched));
    c.pop = &missing;
    active.owner = nullptr;
    assert(!filter.grouped(rows, six, untouched));
    active.owner = &absent;
    assert(!filter.grouped(rows, six, untouched));
    active.owner = &owner;
    assert(untouched.calls == 0);

    assert(check(filter, rows, six) == 6 * 2);
    assert(a.value != 0 && !b.value);
    std::fill(people.begin() + 2, people.end(), &b);
    assert(check(filter, rows, six) == 6 * 513);
    owner.id = 2;
    assert(check(filter, rows, six) == 0);
    std::fill(people.begin() + 2, people.end(), &c);
    owner.id = other.workplace;
    jobs[0] = jobs[511] = &idle;
    jobs[1] = &full;
    check(filter, People(people).first(8192), Jobs(jobs).first(512));
    assert(!a.value && b.value != 0);
    unsigned calls = 0;
    assert(filter.grouped(rows, Jobs(jobs).first(8), [&](People, Jobs run) {
        ++calls;
        assert(run.size() == 8);
        assert(!filter.grouped(rows, Jobs(jobs).first(8), untouched));
    }));
    assert(calls == 1 && !untouched.calls);
}

void varied(Candidates& filter) {
    std::mt19937 rng(1878);
    std::vector<Pop> pops(2048);
    std::vector<Building> buildings(256);
    std::vector<Person> persons(2048);
    std::vector<Job> roles(256);
    std::vector<Person*> people(2048);
    std::vector<Job*> jobs(256);
    for (unsigned trial = 0; trial < 48; ++trial) {
        for (unsigned i = 0; i < people.size(); ++i) {
            pops[i].workplace = rng() % 256;
            persons[i] = {&pops[i], unsigned(rng() % 4), 0};
            people[i] = &persons[i];
        }
        for (unsigned i = 0; i < jobs.size(); ++i) {
            buildings[i].id = rng() % 256;
            roles[i] = {&buildings[i], unsigned(rng() % 4), 1, (i < 6 ? 0 : int(rng() % 2))};
            jobs[i] = &roles[i];
        }
        const unsigned n = 513 + rng() % 1536, m = 6 + rng() % 251;
        people[n - 1] = people[0];
        jobs[m - 1] = jobs[0];
        check(filter, People(people).first(n), Jobs(jobs).first(m));
    }
}

void runtime() {
    namespace rt = v3::employment_runtime;
    auto worker = std::make_unique<rt::Worker>();
    rt::Pop a{}, b{};
    a.workplace = 1;
    b.workplace = 2;
    rt::Person x{}, y{};
    x.pop = &a;
    y.pop = &b;
    rt::Building first{}, second{};
    first.id = 1;
    second.id = 2;
    rt::Job left{}, right{}, idle{};
    left.current = right.current = 1;
    left.owner = &first;
    right.owner = &second;
    std::vector<rt::Person*> rows(513, &x);
    rows[0] = rows[512] = &y;
    rt::Job* roles[] = {&left, &idle, &right, &left, &left, &right, &right};
    rt::View<rt::Person> p{rows.data(), 513, 513};
    rt::View<rt::Job> j{roles, 7, 7};
    unsigned originals = 0;
    auto original = [&](const void* persons, const void* jobs) {
        assert(persons == &p && jobs == &j);
        ++originals;
    };
    bool valid = true;
    auto stable = [&] { return valid; };
    for (unsigned role : {0, 1, 2}) {
        const auto result = worker->run(&p, &j, role, false, stable, original);
        assert(result.outcome == rt::Outcome::shadow && result.eligible);
        assert(result.full == 3078 && result.kept == 1539);
        assert(result.runs == 4);
    }
    assert(originals == 3);
    for (unsigned role : {1, 2}) {
        assert(worker->run(&p, &j, role, true, stable, original).outcome == rt::Outcome::shadow);
    }
    assert(worker->run(&p, &j, 3, true, stable, original).outcome == rt::Outcome::invalid);
    p.count = 2;
    auto small = worker->run(&p, &j, 2, false, stable, original);
    assert(!small.eligible && small.full == 12 && small.kept == 6);
    p.count = 0;
    assert(worker->run(&p, &j, 2, false, stable, original).outcome == rt::Outcome::idle);
    p.count = 514;
    assert(worker->run(&p, &j, 2, false, stable, original).outcome == rt::Outcome::invalid);
    p.count = 513;
    valid = false;
    assert(worker->run(&p, &j, 0, true, stable, original).outcome == rt::Outcome::stale);
    valid = true;
    assert(originals == 10);
    unsigned runs = 0;
    auto native = [&](const void* persons, const void* jobs) {
        assert(persons != &p && jobs != &j);
        auto& part = *static_cast<const rt::View<rt::Person>*>(persons);
        auto& run = *static_cast<const rt::View<rt::Job>*>(jobs);
        assert(part.count == ((runs % 2) ? 2 : 511));
        assert(run.count == (runs == 1 ? 1 : 2));
        assert(worker->run(&p, &j, 0, true, stable, original).outcome == rt::Outcome::invalid);
        ++runs;
    };
    assert(worker->run(&p, &j, 0, true, stable, native).outcome == rt::Outcome::applied);
    assert(runs == 4 && originals == 14);
}

} // namespace

int main() {
    auto filter = std::make_unique<Candidates>();
    boundaries(*filter);
    varied(*filter);
    runtime();
    std::puts("employment candidates: ok");
}
