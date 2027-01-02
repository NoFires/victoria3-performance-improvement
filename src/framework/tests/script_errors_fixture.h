/* SPDX-License-Identifier: MIT */
#ifndef V3MF_SCRIPT_ERRORS_FIXTURE_H
#define V3MF_SCRIPT_ERRORS_FIXTURE_H

#include <assert.h>
#include "../plugins/v3mf-script-errors/errors.h"

/* Windows runners may provide TMP with 8.3 components. Build the fixture
 * with long names so it matches the normalized path of the opened handle. */
static void se_test_temp_dir(wchar_t dir[SE_PATH]) {
    wchar_t tmp[SE_PATH];
    DWORD n = GetTempPathW(SE_PATH, tmp);
    assert(n && n < SE_PATH);
    n = GetLongPathNameW(tmp, dir, SE_PATH);
    assert(n && n < SE_PATH);
}

#endif
