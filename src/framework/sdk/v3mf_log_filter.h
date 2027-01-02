/* SPDX-License-Identifier: MIT
 * Optional process-local counters supplied by the bundled V3TaskQueue.
 * The filter never calls a consumer and neither side transfers log text.
 */
#ifndef V3MF_LOG_FILTER_H
#define V3MF_LOG_FILTER_H
#ifndef V3MF_H
#include "v3mf.h"
#endif

#define V3PERF_LOG_FILTER_SERVICE "v3perf.log_filter.v1"

typedef struct V3PerfLogKey {
    uint64_t a, b;
} V3PerfLogKey;

typedef struct V3PerfLogCounts {
    uint32_t struct_size, reserved;
    uint64_t errors, suppressed, exempt, untracked; /* level 4 only */
    uint64_t critical; /* level 5, always bypasses filtering */
    uint64_t matches, matches_suppressed; /* eligible level 4, optional key */
} V3PerfLogCounts;

typedef struct V3PerfLogFilterV1 {
    uint32_t struct_size, abi_version;
    /* Pass NULL for totals. Caller sets out->struct_size. ENOTFOUND means
     * inactive, EBUSY means retry later. Counts never include synthetic summaries. */
    int (*read)(const V3PerfLogKey *key, V3PerfLogCounts *out);
} V3PerfLogFilterV1;

V3MF_STATIC_ASSERT(sizeof(V3PerfLogCounts)==64, "log counts ABI");
V3MF_STATIC_ASSERT(sizeof(V3PerfLogFilterV1)==16, "log filter ABI");

static inline const V3PerfLogFilterV1 *v3perf_log_filter_get(const V3MF_API *api) {
    if (!V3MF_HAS(api,get_service)) return NULL;
    const V3PerfLogFilterV1 *v = (const V3PerfLogFilterV1 *)api->get_service(V3PERF_LOG_FILTER_SERVICE);
    return v && v->struct_size >= sizeof(*v) && v->abi_version == 1 && v->read ? v : NULL;
}

/* A lookup hint only, never an identity or authorization token. Match the
 * parser's trimmed, non-empty lines and the engine's basename:line prefix. */
static inline void v3perf_log_mix(V3PerfLogKey *key, unsigned char c) {
    key->a = (key->a ^ c) * UINT64_C(1099511628211);
    key->b = (key->b + c + 1) * UINT64_C(0x9e3779b185ebca87);
    key->b ^= key->b >> 31;
}

static inline V3PerfLogKey v3perf_log_key(const char *source, const char *body, size_t bytes) {
    V3PerfLogKey key = {UINT64_C(14695981039346656037), UINT64_C(0x243f6a8885a308d3)};
    const char *name = source;
    for (const char *p = source; *p; ++p)
        if (*p == '/' || *p == '\\') name = p+1;
    while (*name) v3perf_log_mix(&key,(unsigned char)*name++);
    v3perf_log_mix(&key,0);
    int any = 0;
    for (size_t i=0; i<bytes;) {
        size_t first = i;
        while (i < bytes && body[i] != '\n') ++i;
        size_t end = i;
        if (i < bytes) ++i;
        while (first < end && (body[first]==' ' || body[first]=='\t')) ++first;
        while (end > first && (body[end-1]==' ' || body[end-1]=='\t' || body[end-1]=='\r')) --end;
        if (first == end) continue;
        if (any) v3perf_log_mix(&key,'\n');
        any = 1;
        while (first < end) v3perf_log_mix(&key,(unsigned char)body[first++]);
    }
    return key;
}
#endif
