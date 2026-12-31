#pragma once

#include <cstdint>
#include <span>

namespace v3::employment_candidates {

struct Review {
    bool shadow{}, idle{}, mismatch{};
    unsigned active{}, kept{};
};

// BC0AC5 call to BBD2D0. One scratch object per worker.
// The callback may update person amounts, never keys, job rows or pointer arrays.
template<class Person, class Job>
class Candidates {
    static constexpr unsigned max_people = 8192, max_jobs = 512, buckets = 128;
    static constexpr std::uint8_t idle = 255;
    Person* ordered[max_people];
    std::uint8_t keys[max_people];
    bool busy{};

    static std::uint8_t bucket(std::uint32_t id) noexcept {
        return static_cast<std::uint8_t>((id * 2654435769u) >> 25);
    }

public:
    // False permits an unfiltered retry. Validate everything before the first write.
    template<class Adjust>
    bool grouped(std::span<Person* const> people, std::span<Job* const> jobs, Adjust&& adjust,
                 Review* review = nullptr) {
        // A shadow run includes small inputs, but must supply a read-only callback.
        const bool shadow = review && review->shadow;
        if (review) *review = Review{shadow};
        if (busy || people.empty() || people.size() > max_people ||
            jobs.empty() || jobs.size() > max_jobs) return false;
        if (!shadow && (people.size() <= 512 || jobs.size() < 6)) {
            if (review) review->idle = true;
            return false;
        }

        std::uint8_t job_keys[max_jobs];
        unsigned active = 0;
        for (unsigned i = 0; i < jobs.size(); ++i) {
            const auto* job = jobs[i];
            if (!job) return false;
            if (!job->current || job->current <= job->target) {
                job_keys[i] = idle;
                continue;
            }
            if (!job->owner || job->owner->id == UINT32_MAX) return false;
            job_keys[i] = bucket(job->owner->id);
            ++active;
        }
        if (!active || (!shadow && active < 6)) {
            if (review) review->idle = true;
            return false;
        }

        std::uint16_t begin[buckets + 1]{};
        for (unsigned i = 0; i < people.size(); ++i) {
            const auto* row = people[i];
            if (!row || !row->pop) return false;
            keys[i] = bucket(row->pop->workplace);
            ++begin[keys[i]];
        }
        for (unsigned i = 1; i <= buckets; ++i) begin[i] += begin[i - 1];
        for (auto i = people.size(); i-- > 0;) ordered[--begin[keys[i]]] = people[i];

        if (shadow) {
            // Independently walk the source forward, including repeated pointers.
            std::uint16_t seen[buckets]{};
            for (unsigned i = 0; i < people.size(); ++i) {
                const auto key = bucket(people[i]->pop->workplace);
                const unsigned pos = begin[key] + seen[key]++;
                if (pos >= begin[key + 1] || ordered[pos] != people[i]) {
                    review->mismatch = true;
                    return false;
                }
            }
        }
        if (review) review->active = active;

        // Keep inactive jobs and contiguous runs in order. Collisions and alternate
        // professions still go through the callback's full workplace and job rules.
        busy = true;
        struct Reset { bool& flag; ~Reset() { flag = false; } } reset{busy};
        unsigned first = 0, key = idle;
        auto emit = [&](unsigned end) {
            const auto count = static_cast<unsigned>(begin[key + 1] - begin[key]);
            adjust(std::span<Person* const>(ordered + begin[key], count),
                   jobs.subspan(first, end - first));
            first = end;
        };
        for (unsigned i = 0; i < jobs.size(); ++i) {
            if (job_keys[i] == idle) continue;
            if (key != idle && key != job_keys[i]) emit(i);
            key = job_keys[i];
            if (review) review->kept += begin[key + 1] - begin[key];
        }
        emit(static_cast<unsigned>(jobs.size()));
        return true;
    }
};

} // namespace v3::employment_candidates
