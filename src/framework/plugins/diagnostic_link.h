/* SPDX-License-Identifier: MIT
 * Private optional navigation between the two bundled developer tools.
 * Only request a view. Never return game data or execute a console string.
 */
#ifndef V3MF_DIAGNOSTIC_LINK_H
#define V3MF_DIAGNOSTIC_LINK_H
#include "v3mf.h"
#define INSPECTOR_LINK "v3mf.inspector.open.v1"
#define ERRORS_LINK "v3mf.script-errors.resume.v1"

typedef struct {
    uint32_t size, version;
    int (*open)(uint32_t type, uint32_t id);
} DiagnosticLink;

static inline const DiagnosticLink *tool_link(const V3MF_API *api, int inspector) {
    if (!V3MF_HAS(api,get_service_from)) return NULL;
    const DiagnosticLink *link = api->get_service_from(
        inspector ? "v3mf-inspector" : "v3mf-script-errors", inspector ? INSPECTOR_LINK : ERRORS_LINK);
    return link && link->size >= sizeof(*link) && link->version == 1 && link->open ? link : NULL;
}
#endif
