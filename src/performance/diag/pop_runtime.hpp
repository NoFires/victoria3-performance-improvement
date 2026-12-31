#pragma once
#ifdef V3_PROFILE
#include "pop_witness.hpp"
#include "../population/pop_batch.hpp"
#include <memory>
#include <new>

namespace v3::pop_runtime {
namespace pw = pop_witness;
using pw::Attributes;

// One fixed slot per witness. Only values, never game pointers, cross the
// recorded.store(release) -> flush.load(acquire) boundary.
struct Frame {
    std::unique_ptr<Attributes[]> full;
    Attributes values[PopBatch::patch_limit];
    uint16_t edits[PopBatch::patch_limit];
    unsigned changes;
    DWORD producer;
};
inline Frame frames[pw::max_rows]{};
inline pw::Row output[pw::max_rows]{};
// Only the non-reentrant producer sees game pointers or these scratch buffers.
inline pw::Pop page[1024];
inline Attributes current[1024], previous[3][1024];
inline bool enabled{};
inline std::atomic<unsigned> pages{}, fallback{}, reduced{}, reused{}, patched{}, off_thread{};

inline void prepare() noexcept {
    wchar_t mode[2]{};
    enabled = pw::config.first && GetEnvironmentVariableW(L"V3PERF_POP_RUNTIME",mode,2)==1 &&
              mode[0]==L'1';
}

inline Attributes* allocate(unsigned count) noexcept {
    return new (std::nothrow) Attributes[count];
}

template<auto Read = pw::checked, auto Allocate = allocate>
inline unsigned capture(const unsigned char* base, const unsigned char* state, pw::Row& row) noexcept {
    if (!enabled) return pw::capture<Read>(base,state,row);
    pw::Copy copy{page,current};
    const auto error = pw::capture<Read>(base,state,row,&copy);
    SecureZeroMemory(page,sizeof page);
    if (error) return error;
    ++(copy.whole ? pages : fallback);
    const auto i = row.sequence, width = pw::config.count;
    auto* prior = previous[i%width];
    auto& frame = frames[i];
    frame.producer = GetCurrentThreadId();
    frame.changes = PopBatch::patch_limit+1;
    if ((i/width)%13) {
        const auto& prev = pw::rows[i-width];
        if (!prev.error && frames[i-width].producer && prev.role==row.role &&
            prev.generation==row.generation && prev.block==row.block && prev.hour+6==row.hour)
            frame.changes = PopBatch::changed_rows<Attributes>({prior,prev.live},{current,row.live},frame.edits);
    }
    if (frame.changes<=PopBatch::patch_limit) {
        for (unsigned k=0; k<frame.changes; ++k) {
            const auto j = frame.edits[k];
            frame.values[k] = prior[j] = current[j];
        }
        return 0;
    }
    frame.full.reset(row.live>PopBatch::patch_limit ? Allocate(row.live) : nullptr);
    if (row.live>PopBatch::patch_limit && !frame.full) {
        // Never wait for the consumer or reread the game on allocation failure.
        frame.producer = 0;
        for (unsigned j=0; j<row.live; ++j) pw::mix(row.ordered,current[j]);
        std::sort(current,current+row.live);
        for (unsigned j=0; j<row.live; ++j) pw::mix(row.bag,current[j]);
        return 0;
    }
    std::copy_n(current,row.live,frame.full ? frame.full.get() : frame.values);
    std::copy_n(current,row.live,prior);
    return 0;
}

// Replace one occurrence of each old tuple, preserving multiplicity even
// when several physical slots swap attributes or carry identical values.
inline bool patch(Attributes* first, Attributes* last, Attributes before, Attributes after) noexcept {
    auto* p = std::lower_bound(first,last,before);
    if (p==last || *p!=before) return false;
    if (after<before) {
        auto* q = std::lower_bound(first,p,after);
        std::move_backward(q,p,p+1);
        *q = after;
    } else {
        auto* q = std::lower_bound(p+1,last,after);
        std::move(p+1,q,p);
        q[-1] = after;
    }
    return true;
}

// Single consumer under region_order::flushing. The cursor is independent
// of the file writer's retry point and never advances beyond acquired rows.
inline unsigned cursor{};
inline void reduce(unsigned end) noexcept {
    static Attributes ordered[3][1024], cache[3][1024];
    const auto width = pw::config.count;
    for (; cursor<end; ++cursor) {
        const auto i = cursor;
        auto& frame = frames[i];
        auto full = std::move(frame.full);
        auto& row = output[i];
        row = pw::rows[i];
        if (row.error) continue;
        if (!frame.producer) { ++reduced; continue; }
        auto* attrs = ordered[i%width];
        auto* sorted = cache[i%width];
        if (frame.producer!=GetCurrentThreadId()) ++off_thread;
        if (!frame.changes) {
            const auto& prev = output[i-width];
            row.ordered = prev.ordered;
            row.bag = prev.bag;
            ++reused;
            ++reduced;
            continue;
        }
        bool updated = frame.changes<=PopBatch::patch_limit;
        if (!updated) std::copy_n(full ? full.get() : frame.values,row.live,attrs);
        else for (unsigned k=0; k<frame.changes; ++k) {
            const auto j = frame.edits[k];
            updated = updated && patch(sorted,sorted+row.live,attrs[j],frame.values[k]);
            attrs[j] = frame.values[k];
        }
        if (updated) ++patched;
        else {
            std::copy_n(attrs,row.live,sorted);
            std::sort(sorted,sorted+row.live);
        }
        for (unsigned j=0; j<row.live; ++j) {
            pw::mix(row.ordered,attrs[j]);
            pw::mix(row.bag,sorted[j]);
        }
        ++reduced;
    }
}
} // namespace v3::pop_runtime
#endif
