/* SPDX-License-Identifier: MIT
 * Per-file decisions belong to the player, never to a plugin's own manifest. */
#ifndef V3MF_PLUGIN_POLICY_H
#define V3MF_PLUGIN_POLICY_H
#include <windows.h>
#include <stdint.h>

/* 'all' still means the original eight capabilities. Graphics is opt-in. */
#define V3MF_CAP_GFX (1u << 8)
#define V3MF_CAP_VALID (0xffu | V3MF_CAP_GFX)

typedef struct {
    char path_key[65];
    uint32_t requested;
    uint32_t granted;
    int bundled; /* Matched the host's immutable release table, never read from JSON. */
} V3mfPolicy;

void v3mf_policy_key(V3mfPolicy *policy, const wchar_t *file);
const char *v3mf_policy_check(V3mfPolicy *policy, const wchar_t *dir, const char *source,
                              const char *id, const char *sha, const char *build);
HANDLE v3mf_policy_begin(const wchar_t *dir, const char *key, const char *sha);
void v3mf_policy_end(HANDLE guard);
int v3mf_policy_fault(const wchar_t *dir, const char *key, const char *sha,
                      const char *stage, uint32_t code);
#endif
