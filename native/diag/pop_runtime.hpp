#pragma once
#ifdef V3_PROFILE
#include "pop_witness.hpp"
#include "../pop_batch.hpp"

namespace v3::pop_runtime {
namespace pw = pop_witness;
using pw::Attributes;

// One fixed slot per witness. Only values, never game pointers, cross the
// recorded.store(release) -> flush.load(acquire) boundary.
struct Frame {
    Attributes attrs[1024];
    DWORD producer;
};
inline Frame frames[pw::max_rows]{};
inline pw::Row output[pw::max_rows]{};
inline bool enabled{};
inline std::atomic<unsigned> pages{}, fallback{}, reduced{}, reused{}, patched{}, off_thread{};

inline void prepare() noexcept {
    wchar_t mode[2]{};
    enabled = pw::config.first && GetEnvironmentVariableW(L"V3PERF_POP_RUNTIME",mode,2)==1 &&
              mode[0]==L'1';
}

template<auto Read = pw::checked>
inline unsigned capture(const unsigned char* base, const unsigned char* state, pw::Row& row) noexcept {
    if (!enabled) return pw::capture<Read>(base,state,row);
    // The non-reentrant owner alone accesses this scratch page.
    static pw::Pop page[1024];
    auto& frame = frames[row.sequence];
    frame.producer = GetCurrentThreadId();
    pw::Copy copy{page,frame.attrs};
    const auto error = pw::capture<Read>(base,state,row,&copy);
    SecureZeroMemory(page,sizeof page);
    if (!error) ++(copy.whole ? pages : fallback);
    return error;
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
    static Attributes cache[3][1024];
    const auto width = pw::config.count;
    for (; cursor<end; ++cursor) {
        const auto i = cursor;
        auto& row = output[i];
        row = pw::rows[i];
        if (row.error) continue;
        const auto* attrs = frames[i].attrs;
        auto* sorted = cache[i%width];
        if (frames[i].producer!=GetCurrentThreadId()) ++off_thread;
        uint16_t edits[PopBatch::patch_limit];
        auto n = PopBatch::patch_limit+1;
        if ((i/width)%13) {
            const auto& prev = output[i-width];
            if (!prev.error && prev.role==row.role && prev.generation==row.generation &&
                prev.block==row.block && prev.hour+6==row.hour)
                n = PopBatch::changed_rows<Attributes>({frames[i-width].attrs,prev.live},{attrs,row.live},edits);
            if (!n) {
                row.ordered = prev.ordered;
                row.bag = prev.bag;
                ++reused;
                ++reduced;
                continue;
            }
        }
        bool updated = n<=PopBatch::patch_limit;
        for (size_t k=0; updated && k<n; ++k) {
            const auto j = edits[k];
            updated = patch(sorted,sorted+row.live,frames[i-width].attrs[j],attrs[j]);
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
