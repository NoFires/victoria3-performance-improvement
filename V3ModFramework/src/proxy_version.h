/*
 * V3ModFramework - Standalone version.dll Proxy Internal Header
 *
 * SPDX-License-Identifier: MIT
 *
 * Clean-room declaration for optional version.dll forwarding.
 * When V3MF_BUILD_VERSION_PROXY=0, no version.dll symbols are exported.
 */
#ifndef V3MF_PROXY_VERSION_H
#define V3MF_PROXY_VERSION_H

#ifdef __cplusplus
extern "C" {
#endif

/* Returns 1 when compiled as standalone version.dll proxy, 0 otherwise. */
int v3mf_proxy_is_enabled(void);

#ifdef __cplusplus
}
#endif

#endif /* V3MF_PROXY_VERSION_H */
