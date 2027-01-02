/* SPDX-License-Identifier: MIT
 * Optional script error statistics. All queries copy numeric data. Reacquire
 * the provider before each use; never keep the table across service removal.
 */
#ifndef V3MF_ERRORS_H
#define V3MF_ERRORS_H
#include "v3mf.h"

#ifdef __cplusplus
extern "C" {
#endif

#define V3MF_ERRORS_SERVICE "v3mf.errors.v1"
#define V3MF_ERRORS_PROVIDER "v3mf-script-errors"
#define V3MF_ERRORS_VERSION 1u
/* Subscribe via on_event. NULL data, coalesced invalidation only. Any plugin
 * can emit a custom event. Always query the named provider for actual data. */
#define V3MF_EVENT_ERRORS_CHANGED "v3mf.errors.changed.v1"
#define V3MF_ERRORS_MAX_PAGE 64u
#define V3MF_ERRORS_DISK 1u

#define V3MF_ERRORS_WAITING      (1u << 0)
#define V3MF_ERRORS_CATCHING_UP  (1u << 1)
#define V3MF_ERRORS_HISTORY_FULL (1u << 2)
#define V3MF_ERRORS_PARTIAL      (1u << 3) /* gap, invalid or untracked record */
#define V3MF_ERRORS_PENDING      (1u << 4) /* trailing line or record not committed */

#define V3MF_ERROR_SCRIPT       0u
#define V3MF_ERROR_TRIGGER      1u
#define V3MF_ERROR_EFFECT       2u
#define V3MF_ERROR_SCOPE        3u
#define V3MF_ERROR_SYNTAX       4u
#define V3MF_ERROR_DATABASE     5u
#define V3MF_ERROR_GUI          6u
#define V3MF_ERROR_LOCALIZATION 7u
#define V3MF_ERROR_RESOURCE     8u
#define V3MF_ERROR_OTHER        9u
#define V3MF_ERROR_KIND_COUNT  10u

typedef struct V3MF_ErrorCategory {
    uint64_t records, unread;
    uint32_t distinct, reserved;
} V3MF_ErrorCategory;

typedef struct V3MF_ErrorSummary {
    uint32_t struct_size; /* caller sets sizeof(V3MF_ErrorSummary) */
    uint32_t source, flags, distinct;
    uint64_t revision;    /* starts at 1, scoped to this provider lifetime */
    uint64_t records;     /* includes untracked, excludes filter summaries */
    uint64_t unread, current; /* tracked only; current excludes preexisting rotations */
    uint64_t untracked, filter_summaries, gaps, invalid, repaired;
    uint64_t resets, last_reset_at;
    V3MF_ErrorCategory kinds[V3MF_ERROR_KIND_COUNT];
} V3MF_ErrorSummary;

typedef struct V3MF_ErrorEntry {
    uint32_t struct_size, id, kind, line;
    uint32_t file_id, second_file_id; /* opaque, local aliases; zero = unknown */
    uint64_t records, unread, current, last_sequence;
} V3MF_ErrorEntry;

typedef struct V3MF_Errors {
    uint32_t struct_size, abi_version;
    /* Thread-safe, nonblocking. EBUSY before first publication or during
     * an update. The page belongs to the exact revision returned by summary.
     * On EBUSY discard partial results and start again on a later frame. */
    int (*summary)(V3MF_ErrorSummary *out);
    /* 1-based first_id, capacity 1..64, stride sizeof(V3MF_ErrorEntry).
     * ENOTFOUND after the last row. No raw strings or borrowed pointers. */
    int (*read)(uint64_t revision, uint32_t first_id, V3MF_ErrorEntry *out,
                uint32_t capacity, uint32_t stride, uint32_t *written);
} V3MF_Errors;

V3MF_STATIC_ASSERT(sizeof(V3MF_ErrorCategory) == 24, "error category ABI");
V3MF_STATIC_ASSERT(sizeof(V3MF_ErrorSummary) == 344, "error summary ABI");
V3MF_STATIC_ASSERT(sizeof(V3MF_ErrorEntry) == 56, "error entry ABI");
V3MF_STATIC_ASSERT(sizeof(V3MF_Errors) == 24, "errors service ABI");

static inline const V3MF_Errors *v3mf_errors_get(const V3MF_API *api) {
    if (!V3MF_HAS(api,get_service_from)) return NULL;
    const V3MF_Errors *s = (const V3MF_Errors *)api->get_service_from(V3MF_ERRORS_PROVIDER,V3MF_ERRORS_SERVICE);
    return s && s->struct_size >= sizeof(*s) && s->abi_version == V3MF_ERRORS_VERSION &&
           s->summary && s->read ? s : NULL;
}

#ifdef __cplusplus
}
#endif
#endif
