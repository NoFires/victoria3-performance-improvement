/* SPDX-License-Identifier: MIT
 * Compile as either a minimal plugin or the identity checker for the offline test. */
#ifdef FIXTURE_ID
#include "v3mf.h"
V3MF_PLUGIN_MANIFEST_EX(FIXTURE_ID, "1.0.0", "V3Performance", "bundle fixture",
                        "*", NULL, NULL, V3MF_FLAG_EARLY_INIT, 2u);
V3MF_EXPORT int v3mf_plugin_load(const V3MF_API *api) {
    (void)api;
    return V3MF_OK;
}
#else
#include "../src/host_bundled.h"

V3MF_EXPORT int check_bundle(const wchar_t *game_dir, const wchar_t *dll, const char *json_sha256) {
    V3mfPeInspectResult pe;
    if (v3mf_pe_inspect_file(dll, &pe) != V3MF_OK) return -1;
    int match = v3mf_has_bundle() && v3mf_bundle_id(pe.id) && !v3mf_bundle_id("third_party") &&
                v3mf_bundled_plugin(game_dir, dll, &pe, json_sha256);
    v3mf_pe_inspect_close(&pe);
    return match;
}
#endif
