#pragma once

#include <stddef.h>
#include <stdint.h>

/* Internal Windows x64 test boundary. One caller owns each handle. */
typedef struct V3Population V3Population;

typedef struct V3Pop {
    uint32_t state, workforce, dependents, literate;
} V3Pop;

typedef struct V3Totals {
    uint32_t state;
    uint64_t workforce, population, literate;
#ifdef __cplusplus
    bool operator==(const V3Totals&) const = default;
#endif
} V3Totals;

#ifdef V3_POPULATION_BUILD
#define V3_POP_API __declspec(dllexport)
#else
#define V3_POP_API __declspec(dllimport)
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* 0 adapts to CPU availability and batch size. 1..64 (including the caller)
   is an explicit offline benchmark override. NULL on failure. */
V3_POP_API V3Population* v3_population_create(uint32_t threads);

/* Returns 1 on success, 0 on failure. Rows are borrowed for this call only.
   The sorted view belongs to the handle until the next update or destroy.
   A zero count releases the batch. Never call these functions in DllMain. */
V3_POP_API int v3_population_update(V3Population* handle, const V3Pop* rows, size_t count,
                                    const V3Totals** view, size_t* length);
V3_POP_API void v3_population_destroy(V3Population* handle);

#ifdef __cplusplus
}
#endif

#undef V3_POP_API
