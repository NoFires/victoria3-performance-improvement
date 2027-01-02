/* SPDX-License-Identifier: MIT
 * The worker is the only publisher. Readers never touch the private log,
 * text arena, panel state or one another's buffers.
 */
#include "errors.h"
#include "v3mf_errors.h"

static SRWLOCK stats_lock = SRWLOCK_INIT;
static V3MF_ErrorSummary latest;
static V3MF_ErrorEntry entries[SE_MAX];
_Static_assert(sizeof(SeStore)+sizeof(entries)+sizeof(latest) <= 32u*1024u*1024u,
               "keep store and published records within budget");
_Static_assert(SE_SCRIPT == V3MF_ERROR_SCRIPT && SE_TRIGGER == V3MF_ERROR_TRIGGER &&
               SE_EFFECT == V3MF_ERROR_EFFECT && SE_SCOPE == V3MF_ERROR_SCOPE &&
               SE_SYNTAX == V3MF_ERROR_SYNTAX && SE_DATABASE == V3MF_ERROR_DATABASE &&
               SE_GUI == V3MF_ERROR_GUI && SE_LOCALIZATION == V3MF_ERROR_LOCALIZATION &&
               SE_RESOURCE == V3MF_ERROR_RESOURCE && SE_OTHER == V3MF_ERROR_OTHER &&
               SE_KINDS == V3MF_ERROR_KIND_COUNT, "category mapping");

static int read_summary(V3MF_ErrorSummary *out) {
    if (!out || out->struct_size < sizeof(*out)) return V3MF_EARG;
    if (!TryAcquireSRWLockShared(&stats_lock)) return V3MF_EBUSY;
    V3MF_ErrorSummary copy = latest;
    ReleaseSRWLockShared(&stats_lock);
    if (!copy.revision) return V3MF_EBUSY;
    *out = copy;
    return V3MF_OK;
}

static int read_entries(uint64_t revision, uint32_t first, V3MF_ErrorEntry *out,
                        uint32_t capacity, uint32_t stride, uint32_t *written) {
    if (!written) return V3MF_EARG;
    *written = 0;
    if (!revision || !first || !out || !capacity || capacity > V3MF_ERRORS_MAX_PAGE ||
        stride != sizeof(*out)) return V3MF_EARG;
    if (!TryAcquireSRWLockShared(&stats_lock)) return V3MF_EBUSY;
    int rc = V3MF_OK;
    V3MF_ErrorEntry page[V3MF_ERRORS_MAX_PAGE];
    uint32_t n = 0;
    if (latest.revision != revision) rc = V3MF_EBUSY;
    else if (first > latest.distinct) rc = V3MF_ENOTFOUND;
    else {
        n = latest.distinct-first+1;
        if (n > capacity) n = capacity;
        memcpy(page,entries+first-1,n*sizeof(*page));
    }
    ReleaseSRWLockShared(&stats_lock);
    if (n) memcpy(out,page,n*sizeof(*out));
    *written = n;
    return rc;
}

const V3MF_Errors se_errors_service = {
    sizeof(V3MF_Errors), V3MF_ERRORS_VERSION, read_summary, read_entries
};

/* Only the worker writes latest. Rebuild the numeric projection when counts
 * or read marks can have changed, never for idle polls or UI navigation. */
int se_publish_stats(const SeStore *s, const SeReader *r, int marked) {
    V3MF_ErrorSummary next = latest;
    next.struct_size = sizeof(next);
    next.source = V3MF_ERRORS_DISK;
    next.flags = (r->waiting ? V3MF_ERRORS_WAITING : 0) |
                 (r->backlog ? V3MF_ERRORS_CATCHING_UP : 0) |
                 (r->full_at_start ? V3MF_ERRORS_HISTORY_FULL : 0) |
                 (s->dropped || s->invalid || r->gaps ? V3MF_ERRORS_PARTIAL : 0) |
                 (r->parser.active || r->parser.fill || r->parser.bad_line ? V3MF_ERRORS_PENDING : 0);
    next.distinct = s->count;
    next.records = s->total;
    next.untracked = s->dropped;
    next.filter_summaries = s->summaries;
    next.gaps = r->gaps;
    next.invalid = s->invalid;
    next.repaired = s->repaired;
    next.resets = s->boundaries;
    next.last_reset_at = s->last_reset;
    int rebuild = marked || next.records != latest.records;
    if (!rebuild && !memcmp(&next,&latest,sizeof(next))) return 0;
    AcquireSRWLockExclusive(&stats_lock);
    if (rebuild) {
        memset(next.kinds,0,sizeof(next.kinds));
        next.current = next.unread = 0;
        for (uint32_t i=1; i<=s->count; ++i) {
            const SeEntry *e = &s->entries[i];
            const SeGroup *g = &s->buckets[e->group];
            V3MF_ErrorCategory *kind = &next.kinds[g->kind];
            uint64_t unread = e->total-e->seen;
            ++kind->distinct;
            kind->records += e->total;
            kind->unread += unread;
            next.unread += unread;
            next.current += e->current;
            int swap = e->line_file && e->line_file == g->second;
            entries[i-1] = (V3MF_ErrorEntry){
                sizeof(V3MF_ErrorEntry),i,g->kind,e->line,
                swap ? g->second : g->file,swap ? g->file : g->second,
                e->total,unread,e->current,e->last_seq
            };
        }
    }
    int changed = memcmp(&next,&latest,sizeof(next)) != 0;
    if (changed) {
        ++next.revision;
        latest = next;
    }
    ReleaseSRWLockExclusive(&stats_lock);
    return changed;
}
