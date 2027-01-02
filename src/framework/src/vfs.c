/* SPDX-License-Identifier: MIT
 * Host implementation of v3mf.vfs.v1:
 *   - Pre-VFS memory virtual file store (deep-copied, per-owner quotas)
 *   - Early directory & read-only ZIP archive path registration (normalized, no reparse points)
 *   - Thread-safe negative-cache invalidation bridged to v3perf.game.v1
 *   - Deterministic per-owner unmount and fault auto-cleanup
 */
#include "vfs.h"
#include "v3mf_ini.h"
#include "v3mf_safe.h"
#include "v3mf_services.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define VFS_MAX_ENTRIES 1024u
#define VFS_VALID_FLAGS (V3MF_VFS_FLAG_EARLY_ONLY | V3MF_VFS_FLAG_OVERRIDE | V3MF_VFS_FLAG_READONLY)
#define VFS_MAX_WPATH   1024u

typedef struct VfsEntry {
    int       in_use;
    uint64_t  entry_id;
    HMODULE   owner;
    uint32_t  kind;
    uint32_t  flags;
    uint32_t  priority;
    uint32_t  mounted;
    char      key[V3MF_VFS_MAX_PATH];     /* normalized virtual path or pack_id / mount_id */
    wchar_t   full_w[VFS_MAX_WPATH];      /* normalized absolute path for DIRECTORY / ARCHIVE */
    char      full_u8[VFS_MAX_WPATH];     /* slash-normalized UTF-8 path for backend callback */
    uint8_t  *data;                       /* host-owned copy for MEMORY */
    uint64_t  byte_size;
} VfsEntry;

static SRWLOCK vfs_lock = SRWLOCK_INIT;
static volatile LONG64 vfs_neg_epoch = 0;

static struct {
    const V3MF_API  *api;
    VfsCaller        caller;
    VfsMountBackend  backend;
    void            *backend_user;
    int              initialized;
    int              sealed;
    uint64_t         next_id;
    VfsEntry         entries[VFS_MAX_ENTRIES];
} vfs;

static int vfs_valid_id(const char *id) {
    if (!id || !id[0] || id[0] == '.' || id[0] == '_') return 0;
    size_t i = 0;
    for (; i < V3MF_VFS_MAX_PACK_ID; ++i) {
        unsigned char c = (unsigned char)id[i];
        if (!c) return i > 0 && id[i - 1] != '.';
        if (!(c >= 'a' && c <= 'z') && !(c >= 'A' && c <= 'Z') &&
            !(c >= '0' && c <= '9') && c != '_' && c != '-' && c != '.') {
            return 0;
        }
    }
    return 0;
}

static int vfs_normalize_rel_path(const char *src, char *out, size_t cap) {
    if (!src || !out || cap == 0 || !v3mf_path_is_safe_rel(src)) return 0;
    size_t len = strlen(src);
    if (len == 0 || len >= cap || len >= V3MF_VFS_MAX_PATH) return 0;
    int prev_sep = 0;
    for (size_t i = 0; i < len; ++i) {
        char c = (src[i] == '\\') ? '/' : src[i];
        if (c == '/') {
            if (i == 0 || i + 1 == len || prev_sep) return 0;
            prev_sep = 1;
        } else {
            prev_sep = 0;
        }
        out[i] = c;
    }
    out[len] = '\0';
    return 1;
}

static void vfs_strip_trailing_sep_w(wchar_t *path) {
    size_t len = wcslen(path);
    while (len > 3 && (path[len - 1] == L'\\' || path[len - 1] == L'/')) {
        path[--len] = L'\0';
    }
}

/* Check target and every ancestor directory up to (but excluding) the drive root. */
static int vfs_has_reparse_in_chain_w(const wchar_t *full_w) {
    wchar_t cur[VFS_MAX_WPATH];
    size_t len = wcslen(full_w);
    if (len == 0 || len >= VFS_MAX_WPATH) return 1;
    memcpy(cur, full_w, (len + 1) * sizeof(wchar_t));
    vfs_strip_trailing_sep_w(cur);

    for (;;) {
        size_t cur_len = wcslen(cur);
        if (cur_len <= 3) break;
        DWORD attr = GetFileAttributesW(cur);
        if (attr == INVALID_FILE_ATTRIBUTES) return 1;
        if (attr & FILE_ATTRIBUTE_REPARSE_POINT) return 1;
        wchar_t *sep = wcsrchr(cur, L'\\');
        if (!sep || sep <= cur + 2) break;
        *sep = L'\0';
    }
    return 0;
}

static int vfs_normalize_abs_path(const char *abs_utf8, wchar_t *out_w, size_t cap_w,
                                  char *out_u8, size_t cap_u8) {
    if (!abs_utf8 || !out_w || cap_w == 0 || !out_u8 || cap_u8 == 0) return V3MF_EARG;
    size_t len = strlen(abs_utf8);
    if (len < 4 || len >= cap_u8) return V3MF_EARG;

    /* Require local drive-letter absolute path (reject UNC \\server, device \\?\, relative paths). */
    unsigned char d0 = (unsigned char)abs_utf8[0];
    if (!((d0 >= 'A' && d0 <= 'Z') || (d0 >= 'a' && d0 <= 'z')) ||
        abs_utf8[1] != ':' || (abs_utf8[2] != '\\' && abs_utf8[2] != '/')) {
        return V3MF_EARG;
    }

    for (size_t i = 2; i < len; ++i) {
        unsigned char c = (unsigned char)abs_utf8[i];
        if (c < 0x20u || c == ':' || c == '*' || c == '?' || c == '"' ||
            c == '<' || c == '>' || c == '|') {
            return V3MF_EARG;
        }
    }

    /* Reject "." and ".." path segments before canonicalization. */
    const char *seg = abs_utf8 + 2;
    while (*seg) {
        while (*seg == '/' || *seg == '\\') ++seg;
        if (!*seg) break;
        const char *end = seg;
        while (*end && *end != '/' && *end != '\\') ++end;
        size_t slen = (size_t)(end - seg);
        if ((slen == 1 && seg[0] == '.') || (slen == 2 && seg[0] == '.' && seg[1] == '.')) {
            return V3MF_EARG;
        }
        seg = end;
    }

    wchar_t wide[VFS_MAX_WPATH];
    int wlen = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, abs_utf8, -1, wide, (int)VFS_MAX_WPATH);
    if (wlen <= 1) return V3MF_EARG;
    for (int i = 0; i < wlen; ++i) {
        if (wide[i] == L'/') wide[i] = L'\\';
    }

    DWORD full_len = GetFullPathNameW(wide, (DWORD)cap_w, out_w, NULL);
    if (full_len == 0 || full_len >= cap_w) return V3MF_EARG;
    vfs_strip_trailing_sep_w(out_w);
    /* Refuse mounting bare drive root (e.g. C:\). */
    if (wcslen(out_w) <= 3) return V3MF_EARG;

    int u8len = WideCharToMultiByte(CP_UTF8, 0, out_w, -1, out_u8, (int)cap_u8, NULL, NULL);
    if (u8len <= 1) return V3MF_EARG;
    for (int i = 0; i < u8len; ++i) {
        if (out_u8[i] == '\\') out_u8[i] = '/';
    }
    return V3MF_OK;
}

static int vfs_verify_zip_file(const wchar_t *full_w, uint64_t *out_size) {
    if (out_size) *out_size = 0;
    size_t len = wcslen(full_w);
    if (len < 5 || _wcsicmp(full_w + len - 4, L".zip") != 0) return V3MF_EARG;

    HANDLE hf = CreateFileW(full_w, GENERIC_READ, FILE_SHARE_READ, NULL,
                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hf == INVALID_HANDLE_VALUE) return V3MF_ENOTFOUND;

    LARGE_INTEGER fsz;
    uint8_t header[4] = {0};
    DWORD got = 0;
    int ok = GetFileSizeEx(hf, &fsz) && fsz.QuadPart >= 22 &&
             ReadFile(hf, header, sizeof(header), &got, NULL) && got == sizeof(header);
    CloseHandle(hf);
    if (!ok) return V3MF_EARG;

    /* Accept standard ZIP local header (PK\x03\x04) or empty archive EOCD (PK\x05\x06). */
    int sig_ok = (header[0] == 'P' && header[1] == 'K') &&
                 ((header[2] == 0x03u && header[3] == 0x04u) ||
                  (header[2] == 0x05u && header[3] == 0x06u));
    if (!sig_ok) return V3MF_EARG;
    if (out_size) *out_size = (uint64_t)fsz.QuadPart;
    return V3MF_OK;
}

static uint64_t vfs_invalidate_neg_cache(void) {
    const V3MF_API *api = NULL;
    AcquireSRWLockShared(&vfs_lock);
    api = vfs.api;
    ReleaseSRWLockShared(&vfs_lock);

    if (api) {
        const V3PerfGameV1 *game = v3perf_game_get(api);
        if (game) game->invalidate_vfs_neg_cache();
    }
    return (uint64_t)InterlockedIncrement64(&vfs_neg_epoch);
}

static int vfs_check_write_gate_locked(uint32_t flags, HMODULE *out_owner) {
    if (!vfs.initialized || !vfs.caller) return V3MF_EPERM;
    if ((flags & ~VFS_VALID_FLAGS) != 0u) return V3MF_EARG;
    HMODULE owner = vfs.caller();
    if (!owner) return V3MF_EPERM;
    if (vfs.sealed) return V3MF_EBUSY;
    if (flags & V3MF_VFS_FLAG_EARLY_ONLY) {
        if (!vfs.api || !V3MF_HAS(vfs.api, is_early_init_phase) || !vfs.api->is_early_init_phase()) {
            return V3MF_EBUSY;
        }
    }
    *out_owner = owner;
    return V3MF_OK;
}

static int vfs_find_free_slot_locked(void) {
    for (uint32_t i = 0; i < VFS_MAX_ENTRIES; ++i) {
        if (!vfs.entries[i].in_use) return (int)i;
    }
    return -1;
}

static int vfs_find_by_id_locked(uint64_t entry_id) {
    for (uint32_t i = 0; i < VFS_MAX_ENTRIES; ++i) {
        if (vfs.entries[i].in_use && vfs.entries[i].entry_id == entry_id) return (int)i;
    }
    return -1;
}

static int vfs_mount_memory_file(const char *virtual_path, const void *bytes, size_t size, uint32_t flags) {
    char norm_path[V3MF_VFS_MAX_PATH];
    if (!vfs_normalize_rel_path(virtual_path, norm_path, sizeof(norm_path))) return V3MF_EARG;
    if (size > 0 && !bytes) return V3MF_EARG;
    if (size > V3MF_VFS_QUOTA_BYTES) return V3MF_EQUOTA;

    uint8_t *copy = NULL;
    if (size > 0) {
        copy = (uint8_t *)malloc(size);
        if (!copy) return V3MF_EFAIL;
        memcpy(copy, bytes, size);
    }

    HMODULE owner = NULL;
    VfsMountBackend backend = NULL;
    void *backend_user = NULL;
    uint64_t entry_id = 0;
    uint8_t *retired_bufs[VFS_MAX_ENTRIES];
    uint32_t retired_count = 0;

    AcquireSRWLockExclusive(&vfs_lock);
    int rc = vfs_check_write_gate_locked(flags, &owner);
    if (rc == V3MF_OK) {
        uint32_t owner_files = 0;
        uint64_t owner_bytes = 0;
        uint32_t max_prio = 0;
        int has_self_mounted = 0;
        uint64_t self_mounted_bytes = 0;
        int has_conflict = 0;

        for (uint32_t i = 0; i < VFS_MAX_ENTRIES; ++i) {
            const VfsEntry *e = &vfs.entries[i];
            if (!e->in_use) continue;
            if (e->kind == V3MF_VFS_KIND_MEMORY && e->owner == owner) {
                ++owner_files;
                owner_bytes += e->byte_size;
            }
            if (e->kind == V3MF_VFS_KIND_MEMORY && v3mf_ascii_ieq(e->key, norm_path)) {
                if (e->priority > max_prio) max_prio = e->priority;
                if (e->owner == owner) {
                    if (e->mounted && !has_self_mounted) {
                        has_self_mounted = 1;
                        self_mounted_bytes = e->byte_size;
                    }
                    has_conflict = 1;
                } else {
                    has_conflict = 1;
                }
            }
        }

        if (has_conflict && !(flags & V3MF_VFS_FLAG_OVERRIDE)) {
            rc = V3MF_EEXIST;
        } else {
            uint32_t effective_files = has_self_mounted ? owner_files : (owner_files + 1u);
            uint64_t effective_bytes = owner_bytes - self_mounted_bytes;
            if (effective_files > V3MF_VFS_QUOTA_FILES ||
                effective_bytes > (uint64_t)V3MF_VFS_QUOTA_BYTES ||
                (uint64_t)size > (uint64_t)V3MF_VFS_QUOTA_BYTES - effective_bytes) {
                rc = V3MF_EQUOTA;
            } else {
                /* Always allocate an independent slot + fresh entry_id so concurrent
                 * OVERRIDE calls never mutate or double-free another thread's buffer. */
                int slot = vfs_find_free_slot_locked();
                if (slot < 0) {
                    rc = V3MF_EQUOTA;
                } else {
                    VfsEntry *e = &vfs.entries[slot];
                    backend = vfs.backend;
                    backend_user = vfs.backend_user;
                    memset(e, 0, sizeof(*e));
                    e->in_use = 1;
                    e->entry_id = ++vfs.next_id;
                    entry_id = e->entry_id;
                    e->owner = owner;
                    e->kind = V3MF_VFS_KIND_MEMORY;
                    memcpy(e->key, norm_path, strlen(norm_path) + 1);
                    e->flags = flags;
                    e->priority = has_conflict ? (max_prio + 1u) : 1u;
                    e->mounted = backend ? 0u : 1u;
                    e->data = copy;
                    e->byte_size = (uint64_t)size;
                    copy = NULL; /* ownership transferred to new slot */

                    if (!backend) {
                        /* Commit immediately and retire older mounted slots for the same owner+key. */
                        for (uint32_t i = 0; i < VFS_MAX_ENTRIES; ++i) {
                            VfsEntry *old = &vfs.entries[i];
                            if (!old->in_use || old->entry_id == entry_id) continue;
                            if (old->kind == V3MF_VFS_KIND_MEMORY && old->owner == owner &&
                                old->mounted && old->entry_id < entry_id &&
                                v3mf_ascii_ieq(old->key, norm_path)) {
                                if (old->data) retired_bufs[retired_count++] = old->data;
                                memset(old, 0, sizeof(*old));
                            }
                        }
                    }
                }
            }
        }
    }
    ReleaseSRWLockExclusive(&vfs_lock);

    if (rc != V3MF_OK) {
        free(copy);
        return rc;
    }

    if (backend) {
        int bok = backend(norm_path, V3MF_VFS_KIND_MEMORY, flags, backend_user);
        AcquireSRWLockExclusive(&vfs_lock);
        int idx = vfs_find_by_id_locked(entry_id);
        if (idx < 0) {
            /* Owner was disabled concurrently while backend was running. */
            rc = V3MF_EPERM;
        } else if (!bok) {
            /* Roll back only this thread's newly allocated slot; never touch older/newer slots. */
            VfsEntry *e = &vfs.entries[idx];
            if (e->data) retired_bufs[retired_count++] = e->data;
            memset(e, 0, sizeof(*e));
            rc = V3MF_EFAIL;
        } else {
            /* Check if a newer concurrent OVERRIDE by the same owner already committed. */
            int superseded = 0;
            for (uint32_t i = 0; i < VFS_MAX_ENTRIES; ++i) {
                const VfsEntry *other = &vfs.entries[i];
                if (!other->in_use || other->entry_id == entry_id) continue;
                if (other->kind == V3MF_VFS_KIND_MEMORY && other->owner == owner &&
                    other->mounted && other->entry_id > entry_id &&
                    v3mf_ascii_ieq(other->key, norm_path)) {
                    superseded = 1;
                    break;
                }
            }
            if (superseded) {
                VfsEntry *e = &vfs.entries[idx];
                if (e->data) retired_bufs[retired_count++] = e->data;
                memset(e, 0, sizeof(*e));
            } else {
                vfs.entries[idx].mounted = 1u;
                for (uint32_t i = 0; i < VFS_MAX_ENTRIES; ++i) {
                    VfsEntry *old = &vfs.entries[i];
                    if (!old->in_use || old->entry_id == entry_id) continue;
                    if (old->kind == V3MF_VFS_KIND_MEMORY && old->owner == owner &&
                        old->mounted && old->entry_id < entry_id &&
                        v3mf_ascii_ieq(old->key, norm_path)) {
                        if (old->data) retired_bufs[retired_count++] = old->data;
                        memset(old, 0, sizeof(*old));
                    }
                }
            }
            rc = V3MF_OK;
        }
        ReleaseSRWLockExclusive(&vfs_lock);
    }

    for (uint32_t i = 0; i < retired_count; ++i) free(retired_bufs[i]);
    if (rc == V3MF_OK) vfs_invalidate_neg_cache();
    return rc;
}

static int vfs_mount_path_common(const char *id, const char *abs_utf8, uint32_t flags, int allow_archive) {
    if (!vfs_valid_id(id)) return V3MF_EARG;
    if (v3mf_ascii_ieq(id, "v3mf.settings")) return V3MF_EPERM;

    /* Enforce authorization and registration window before touching the filesystem. */
    HMODULE pre_owner = NULL;
    AcquireSRWLockShared(&vfs_lock);
    int gate_rc = vfs_check_write_gate_locked(flags, &pre_owner);
    ReleaseSRWLockShared(&vfs_lock);
    if (gate_rc != V3MF_OK) return gate_rc;

    wchar_t full_w[VFS_MAX_WPATH];
    char full_u8[VFS_MAX_WPATH];
    int nrc = vfs_normalize_abs_path(abs_utf8, full_w, VFS_MAX_WPATH, full_u8, sizeof(full_u8));
    if (nrc != V3MF_OK) return nrc;

    DWORD attr = GetFileAttributesW(full_w);
    if (attr == INVALID_FILE_ATTRIBUTES) return V3MF_ENOTFOUND;
    if (vfs_has_reparse_in_chain_w(full_w)) return V3MF_EPERM;

    uint32_t kind = V3MF_VFS_KIND_DIRECTORY;
    uint32_t effective_flags = flags;
    uint64_t byte_size = 0;

    if (attr & FILE_ATTRIBUTE_DIRECTORY) {
        kind = V3MF_VFS_KIND_DIRECTORY;
    } else if (allow_archive) {
        int zrc = vfs_verify_zip_file(full_w, &byte_size);
        if (zrc != V3MF_OK) return zrc;
        kind = V3MF_VFS_KIND_ARCHIVE;
        effective_flags |= V3MF_VFS_FLAG_READONLY;
    } else {
        return V3MF_EARG;
    }

    HMODULE owner = NULL;
    VfsMountBackend backend = NULL;
    void *backend_user = NULL;
    uint64_t entry_id = 0;

    AcquireSRWLockExclusive(&vfs_lock);
    int rc = vfs_check_write_gate_locked(effective_flags, &owner);
    if (rc == V3MF_OK) {
        uint32_t owner_mounts = 0;
        uint32_t max_prio = 0;
        int has_self_mounted = 0;
        int has_conflict = 0;

        for (uint32_t i = 0; i < VFS_MAX_ENTRIES; ++i) {
            const VfsEntry *e = &vfs.entries[i];
            if (!e->in_use) continue;
            if (e->kind != V3MF_VFS_KIND_MEMORY && e->owner == owner) {
                ++owner_mounts;
            }
            if (e->kind != V3MF_VFS_KIND_MEMORY) {
                int id_match = v3mf_ascii_ieq(e->key, id);
                int path_match = (_wcsicmp(e->full_w, full_w) == 0);
                if (id_match || path_match) {
                    if (e->priority > max_prio) max_prio = e->priority;
                    if (id_match && e->owner == owner && e->mounted) has_self_mounted = 1;
                    has_conflict = 1;
                }
            }
        }

        if (has_conflict && !(effective_flags & V3MF_VFS_FLAG_OVERRIDE)) {
            rc = V3MF_EEXIST;
        } else if (!has_self_mounted && owner_mounts >= V3MF_VFS_QUOTA_MOUNTS) {
            rc = V3MF_EQUOTA;
        } else {
            /* Always allocate an independent slot + fresh entry_id to eliminate in-place OVERRIDE races. */
            int slot = vfs_find_free_slot_locked();
            if (slot < 0) {
                rc = V3MF_EQUOTA;
            } else {
                VfsEntry *e = &vfs.entries[slot];
                backend = vfs.backend;
                backend_user = vfs.backend_user;
                memset(e, 0, sizeof(*e));
                e->in_use = 1;
                e->entry_id = ++vfs.next_id;
                entry_id = e->entry_id;
                e->owner = owner;
                memcpy(e->key, id, strlen(id) + 1);
                e->kind = kind;
                e->flags = effective_flags;
                e->priority = has_conflict ? (max_prio + 1u) : 1u;
                e->mounted = backend ? 0u : 1u;
                memcpy(e->full_w, full_w, (wcslen(full_w) + 1) * sizeof(wchar_t));
                memcpy(e->full_u8, full_u8, strlen(full_u8) + 1);
                e->byte_size = byte_size;

                if (!backend) {
                    for (uint32_t i = 0; i < VFS_MAX_ENTRIES; ++i) {
                        VfsEntry *old = &vfs.entries[i];
                        if (!old->in_use || old->entry_id == entry_id) continue;
                        if (old->kind != V3MF_VFS_KIND_MEMORY && old->owner == owner &&
                            old->mounted && old->entry_id < entry_id &&
                            v3mf_ascii_ieq(old->key, id)) {
                            memset(old, 0, sizeof(*old));
                        }
                    }
                }
            }
        }
    }
    ReleaseSRWLockExclusive(&vfs_lock);

    if (rc != V3MF_OK) return rc;

    if (backend) {
        int bok = backend(full_u8, kind, effective_flags, backend_user);
        AcquireSRWLockExclusive(&vfs_lock);
        int idx = vfs_find_by_id_locked(entry_id);
        if (idx < 0) {
            rc = V3MF_EPERM;
        } else if (!bok) {
            memset(&vfs.entries[idx], 0, sizeof(vfs.entries[idx]));
            rc = V3MF_EFAIL;
        } else {
            int superseded = 0;
            for (uint32_t i = 0; i < VFS_MAX_ENTRIES; ++i) {
                const VfsEntry *other = &vfs.entries[i];
                if (!other->in_use || other->entry_id == entry_id) continue;
                if (other->kind != V3MF_VFS_KIND_MEMORY && other->owner == owner &&
                    other->mounted && other->entry_id > entry_id &&
                    v3mf_ascii_ieq(other->key, id)) {
                    superseded = 1;
                    break;
                }
            }
            if (superseded) {
                memset(&vfs.entries[idx], 0, sizeof(vfs.entries[idx]));
            } else {
                vfs.entries[idx].mounted = 1u;
                for (uint32_t i = 0; i < VFS_MAX_ENTRIES; ++i) {
                    VfsEntry *old = &vfs.entries[i];
                    if (!old->in_use || old->entry_id == entry_id) continue;
                    if (old->kind != V3MF_VFS_KIND_MEMORY && old->owner == owner &&
                        old->mounted && old->entry_id < entry_id &&
                        v3mf_ascii_ieq(old->key, id)) {
                        memset(old, 0, sizeof(*old));
                    }
                }
            }
            rc = V3MF_OK;
        }
        ReleaseSRWLockExclusive(&vfs_lock);
    }

    if (rc == V3MF_OK) vfs_invalidate_neg_cache();
    return rc;
}

static int vfs_mount_directory(const char *pack_id, const char *abs_utf8_dir, uint32_t flags) {
    return vfs_mount_path_common(pack_id, abs_utf8_dir, flags, 0);
}

static int vfs_mount_archive_path(const char *mount_id, const char *abs_utf8_path, uint32_t flags) {
    return vfs_mount_path_common(mount_id, abs_utf8_path, flags, 1);
}

static int vfs_remove_owner_internal(HMODULE owner) {
    int removed = 0;
    uint8_t *to_free[VFS_MAX_ENTRIES];
    uint32_t free_count = 0;

    AcquireSRWLockExclusive(&vfs_lock);
    for (uint32_t i = 0; i < VFS_MAX_ENTRIES; ++i) {
        VfsEntry *e = &vfs.entries[i];
        if (!e->in_use || e->owner != owner) continue;
        if (e->data) to_free[free_count++] = e->data;
        memset(e, 0, sizeof(*e));
        ++removed;
    }
    ReleaseSRWLockExclusive(&vfs_lock);

    for (uint32_t i = 0; i < free_count; ++i) free(to_free[i]);
    if (removed > 0) vfs_invalidate_neg_cache();
    return removed;
}

static int vfs_unmount_owner(void) {
    HMODULE owner = NULL;
    AcquireSRWLockShared(&vfs_lock);
    int ready = vfs.initialized && vfs.caller != NULL;
    VfsCaller caller = vfs.caller;
    ReleaseSRWLockShared(&vfs_lock);

    if (!ready) return V3MF_EPERM;
    owner = caller();
    if (!owner) return V3MF_EPERM;
    vfs_remove_owner_internal(owner);
    return V3MF_OK;
}

static int vfs_query_mount(const char *virtual_path_or_id, V3MF_VfsMountInfo *out) {
    if (!virtual_path_or_id || !virtual_path_or_id[0] || !out || out->struct_size < sizeof(*out)) {
        return V3MF_EARG;
    }
    char probe[VFS_MAX_WPATH];
    size_t len = strlen(virtual_path_or_id);
    if (len >= sizeof(probe)) return V3MF_EARG;
    for (size_t i = 0; i < len; ++i) {
        probe[i] = (virtual_path_or_id[i] == '\\') ? '/' : virtual_path_or_id[i];
    }
    probe[len] = '\0';

    V3MF_VfsMountInfo best;
    memset(&best, 0, sizeof(best));
    int found = 0;
    uint64_t best_id = 0;

    AcquireSRWLockShared(&vfs_lock);
    if (!vfs.initialized) {
        ReleaseSRWLockShared(&vfs_lock);
        return V3MF_ENOTFOUND;
    }
    for (uint32_t i = 0; i < VFS_MAX_ENTRIES; ++i) {
        const VfsEntry *e = &vfs.entries[i];
        if (!e->in_use || !e->mounted) continue;
        int match = v3mf_ascii_ieq(e->key, probe) ||
                    (e->kind != V3MF_VFS_KIND_MEMORY && v3mf_ascii_ieq(e->full_u8, probe));
        if (!match) continue;
        if (!found || e->priority > best.priority ||
            (e->priority == best.priority && e->entry_id > best_id)) {
            found = 1;
            best_id = e->entry_id;
            best.struct_size = (uint32_t)sizeof(V3MF_VfsMountInfo);
            best.flags = e->flags;
            best.priority = e->priority;
            best.mounted = e->mounted;
            best.kind = e->kind;
            best.reserved = 0u;
            best.byte_size = e->byte_size;
        }
    }
    ReleaseSRWLockShared(&vfs_lock);

    if (!found) return V3MF_ENOTFOUND;
    *out = best;
    return V3MF_OK;
}

void v3mf_vfs_init(const V3MF_API *api, VfsCaller caller) {
    if (!api || !caller) return;
    AcquireSRWLockExclusive(&vfs_lock);
    if (!vfs.initialized) {
        vfs.api = api;
        vfs.caller = caller;
        vfs.initialized = 1;
        vfs.sealed = 0;
    }
    ReleaseSRWLockExclusive(&vfs_lock);
}

void v3mf_vfs_set_backend(VfsMountBackend backend, void *user) {
    AcquireSRWLockExclusive(&vfs_lock);
    vfs.backend = backend;
    vfs.backend_user = user;
    ReleaseSRWLockExclusive(&vfs_lock);
}

void v3mf_vfs_seal_registration(void) {
    AcquireSRWLockExclusive(&vfs_lock);
    vfs.sealed = 1;
    ReleaseSRWLockExclusive(&vfs_lock);
}

void v3mf_vfs_disable(HMODULE owner) {
    if (!owner) return;
    vfs_remove_owner_internal(owner);
}

void v3mf_vfs_shutdown(void) {
    uint8_t *to_free[VFS_MAX_ENTRIES];
    uint32_t free_count = 0;

    AcquireSRWLockExclusive(&vfs_lock);
    for (uint32_t i = 0; i < VFS_MAX_ENTRIES; ++i) {
        if (vfs.entries[i].in_use && vfs.entries[i].data) {
            to_free[free_count++] = vfs.entries[i].data;
        }
    }
    memset(&vfs, 0, sizeof(vfs));
    ReleaseSRWLockExclusive(&vfs_lock);

    for (uint32_t i = 0; i < free_count; ++i) free(to_free[i]);
}

const V3MF_Vfs *v3mf_vfs_service(void) {
    static const V3MF_Vfs service = {
        (uint32_t)sizeof(V3MF_Vfs),
        V3MF_VFS_VERSION,
        vfs_mount_memory_file,
        vfs_mount_directory,
        vfs_mount_archive_path,
        vfs_unmount_owner,
        vfs_query_mount,
        vfs_invalidate_neg_cache
    };
    int ready = 0;
    AcquireSRWLockShared(&vfs_lock);
    ready = vfs.initialized;
    ReleaseSRWLockShared(&vfs_lock);
    return ready ? &service : NULL;
}

int v3mf_vfs_is_registered_root_w(const wchar_t *full_path_w) {
    if (!full_path_w || !full_path_w[0]) return 0;
    wchar_t norm[VFS_MAX_WPATH];
    DWORD n = GetFullPathNameW(full_path_w, (DWORD)VFS_MAX_WPATH, norm, NULL);
    if (n == 0 || n >= VFS_MAX_WPATH) return 0;
    vfs_strip_trailing_sep_w(norm);

    int matched = 0;
    AcquireSRWLockShared(&vfs_lock);
    if (vfs.initialized) {
        for (uint32_t i = 0; i < VFS_MAX_ENTRIES; ++i) {
            const VfsEntry *e = &vfs.entries[i];
            if (!e->in_use || !e->mounted || e->kind == V3MF_VFS_KIND_MEMORY) continue;
            if (_wcsicmp(e->full_w, norm) == 0) {
                matched = 1;
                break;
            }
        }
    }
    ReleaseSRWLockShared(&vfs_lock);
    return matched;
}

int v3mf_vfs_has_mount_id(const char *id) {
    if (!id || !id[0]) return 0;
    int found = 0;
    AcquireSRWLockShared(&vfs_lock);
    if (vfs.initialized) {
        for (uint32_t i = 0; i < VFS_MAX_ENTRIES; ++i) {
            const VfsEntry *e = &vfs.entries[i];
            if (e->in_use && e->kind != V3MF_VFS_KIND_MEMORY && v3mf_ascii_ieq(e->key, id)) {
                found = 1;
                break;
            }
        }
    }
    ReleaseSRWLockShared(&vfs_lock);
    return found;
}

int v3mf_vfs_read_memory_file(const char *virtual_path, void *out, size_t capacity, size_t *out_size) {
    if (out_size) *out_size = 0;
    char norm_path[V3MF_VFS_MAX_PATH];
    if (!vfs_normalize_rel_path(virtual_path, norm_path, sizeof(norm_path))) return V3MF_EARG;

    int rc = V3MF_ENOTFOUND;
    uint32_t best_prio = 0;
    uint64_t best_id = 0;
    int best_idx = -1;

    AcquireSRWLockShared(&vfs_lock);
    if (vfs.initialized) {
        for (uint32_t i = 0; i < VFS_MAX_ENTRIES; ++i) {
            const VfsEntry *e = &vfs.entries[i];
            if (!e->in_use || !e->mounted || e->kind != V3MF_VFS_KIND_MEMORY) continue;
            if (!v3mf_ascii_ieq(e->key, norm_path)) continue;
            if (best_idx < 0 || e->priority > best_prio ||
                (e->priority == best_prio && e->entry_id > best_id)) {
                best_idx = (int)i;
                best_prio = e->priority;
                best_id = e->entry_id;
            }
        }
        if (best_idx >= 0) {
            const VfsEntry *e = &vfs.entries[best_idx];
            if (out_size) *out_size = (size_t)e->byte_size;
            if (e->byte_size == 0) {
                rc = V3MF_OK;
            } else if (!out || capacity < (size_t)e->byte_size) {
                rc = V3MF_EQUOTA;
            } else {
                memcpy(out, e->data, (size_t)e->byte_size);
                rc = V3MF_OK;
            }
        }
    }
    ReleaseSRWLockShared(&vfs_lock);
    return rc;
}
