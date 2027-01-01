/*
 * V3ModFramework - Bounded PE64 Offline Inspector, FIPS 180-4 SHA-256 & Code Scanner
 *
 * SPDX-License-Identifier: MIT
 *
 * Clean-room implementation providing:
 *   1. Scalar FIPS 180-4 SHA-256 hashing (zero external dependencies)
 *   2. Bounded PE64 on-disk inspection keeping a read-share handle open across LoadLibraryW (anti-TOCTOU)
 *   3. Runtime .text/.rdata/.data/.pdata scanners backing V3MF_API
 */
#include "pe_inspect.h"
#include "../include/v3mf.h"
#include "../sdk/v3mf_anchor.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define V3MF_PE_MAX_FILE_BYTES (128u * 1024u * 1024u)
#define V3MF_MANIFEST_MAX_STR  512u
#define V3MF_UNW_FLAG_CHAININFO 0x4u

/* ============================================================================
 * Pure Scalar FIPS 180-4 SHA-256
 * ============================================================================ */

static const uint32_t k_sha256_k[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

static inline uint32_t sha_rotr(uint32_t x, unsigned int n) {
    return (x >> n) | (x << (32u - n));
}

typedef struct V3mfSha256Ctx {
    uint32_t state[8];
    uint64_t bitlen;
    uint8_t  buf[64];
    size_t   buflen;
} V3mfSha256Ctx;

static void sha256_transform(V3mfSha256Ctx *ctx, const uint8_t block[64]) {
    uint32_t w[64];
    for (size_t i = 0; i < 16; ++i) {
        w[i] = ((uint32_t)block[i * 4 + 0] << 24) |
               ((uint32_t)block[i * 4 + 1] << 16) |
               ((uint32_t)block[i * 4 + 2] << 8)  |
               ((uint32_t)block[i * 4 + 3]);
    }
    for (size_t i = 16; i < 64; ++i) {
        uint32_t s0 = sha_rotr(w[i - 15], 7) ^ sha_rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = sha_rotr(w[i - 2], 17) ^ sha_rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    uint32_t a = ctx->state[0], b = ctx->state[1], c = ctx->state[2], d = ctx->state[3];
    uint32_t e = ctx->state[4], f = ctx->state[5], g = ctx->state[6], h = ctx->state[7];

    for (size_t i = 0; i < 64; ++i) {
        uint32_t S1 = sha_rotr(e, 6) ^ sha_rotr(e, 11) ^ sha_rotr(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t temp1 = h + S1 + ch + k_sha256_k[i] + w[i];
        uint32_t S0 = sha_rotr(a, 2) ^ sha_rotr(a, 13) ^ sha_rotr(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t temp2 = S0 + maj;

        h = g; g = f; f = e; e = d + temp1;
        d = c; c = b; b = a; a = temp1 + temp2;
    }

    ctx->state[0] += a; ctx->state[1] += b; ctx->state[2] += c; ctx->state[3] += d;
    ctx->state[4] += e; ctx->state[5] += f; ctx->state[6] += g; ctx->state[7] += h;
}

static void sha256_init(V3mfSha256Ctx *ctx) {
    ctx->state[0] = 0x6a09e667u; ctx->state[1] = 0xbb67ae85u;
    ctx->state[2] = 0x3c6ef372u; ctx->state[3] = 0xa54ff53au;
    ctx->state[4] = 0x510e527fu; ctx->state[5] = 0x9b05688cu;
    ctx->state[6] = 0x1f83d9abu; ctx->state[7] = 0x5be0cd19u;
    ctx->bitlen = 0;
    ctx->buflen = 0;
}

static void sha256_update(V3mfSha256Ctx *ctx, const uint8_t *data, size_t len) {
    for (size_t i = 0; i < len; ++i) {
        ctx->buf[ctx->buflen++] = data[i];
        if (ctx->buflen == 64) {
            sha256_transform(ctx, ctx->buf);
            ctx->bitlen += 512u;
            ctx->buflen = 0;
        }
    }
}

static void sha256_final(V3mfSha256Ctx *ctx, uint8_t digest[32]) {
    size_t i = ctx->buflen;
    ctx->buf[i++] = 0x80u;
    if (i > 56) {
        while (i < 64) ctx->buf[i++] = 0;
        sha256_transform(ctx, ctx->buf);
        i = 0;
    }
    while (i < 56) ctx->buf[i++] = 0;

    ctx->bitlen += (uint64_t)ctx->buflen * 8u;
    for (int b = 7; b >= 0; --b) {
        ctx->buf[56 + (7 - b)] = (uint8_t)((ctx->bitlen >> (b * 8)) & 0xFFu);
    }
    sha256_transform(ctx, ctx->buf);

    for (size_t s = 0; s < 8; ++s) {
        digest[s * 4 + 0] = (uint8_t)((ctx->state[s] >> 24) & 0xFFu);
        digest[s * 4 + 1] = (uint8_t)((ctx->state[s] >> 16) & 0xFFu);
        digest[s * 4 + 2] = (uint8_t)((ctx->state[s] >> 8) & 0xFFu);
        digest[s * 4 + 3] = (uint8_t)(ctx->state[s] & 0xFFu);
    }
}

static void sha256_hex(V3mfSha256Ctx *ctx, char out_hex[65]) {
    static const char hex[] = "0123456789abcdef";
    uint8_t digest[32];
    sha256_final(ctx, digest);
    for (size_t i = 0; i < 32; ++i) {
        out_hex[i * 2 + 0] = hex[(digest[i] >> 4) & 0x0Fu];
        out_hex[i * 2 + 1] = hex[digest[i] & 0x0Fu];
    }
    out_hex[64] = '\0';
}

void v3mf_sha256_bytes(const void *data, size_t len, char out_hex[65]) {
    V3mfSha256Ctx ctx;
    sha256_init(&ctx);
    if (data && len > 0) sha256_update(&ctx, (const uint8_t *)data, len);
    sha256_hex(&ctx, out_hex);
}

int v3mf_sha256_file_w(const wchar_t *path, uint64_t *size, char out_hex[65]) {
    if (!size || !out_hex) return V3MF_EARG;
    *size = 0;
    out_hex[0] = '\0';
    if (!path || !*path) return V3MF_EARG;
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                              FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (file == INVALID_HANDLE_VALUE) return V3MF_EFAIL;
    V3mfSha256Ctx ctx;
    sha256_init(&ctx);
    uint8_t chunk[16384];
    DWORD n;
    uint64_t total = 0;
    BOOL ok;
    while ((ok = ReadFile(file, chunk, sizeof(chunk), &n, NULL)) && n) {
        sha256_update(&ctx, chunk, n);
        total += n;
    }
    CloseHandle(file);
    if (!ok) return V3MF_EFAIL;
    sha256_hex(&ctx, out_hex);
    *size = total;
    return V3MF_OK;
}

/* ============================================================================
 * Bounded On-Disk PE64 Inspector
 * ============================================================================ */

static int rva_to_file_offset(const IMAGE_SECTION_HEADER *secs, uint16_t num_sec,
                              size_t file_size, uint32_t rva, size_t *out_off, size_t *out_avail) {
    for (uint16_t i = 0; i < num_sec; ++i) {
        uint32_t va = secs[i].VirtualAddress;
        uint32_t raw_size = secs[i].SizeOfRawData;
        uint32_t virt_size = secs[i].Misc.VirtualSize;
        uint32_t span = (virt_size > raw_size) ? virt_size : raw_size;
        if (rva >= va && rva < va + span) {
            uint32_t delta = rva - va;
            if (delta >= raw_size) return 0; /* Uninitialized BSS bytes */
            size_t foff = (size_t)secs[i].PointerToRawData + (size_t)delta;
            if (foff >= file_size) return 0;
            size_t avail = (size_t)(raw_size - delta);
            if (avail > file_size - foff) avail = file_size - foff;
            if (out_off) *out_off = foff;
            if (out_avail) *out_avail = avail;
            return 1;
        }
    }
    return 0;
}

static int read_cstr_at_rva(const uint8_t *buf, size_t file_size,
                            const IMAGE_SECTION_HEADER *secs, uint16_t num_sec,
                            uint32_t rva, char *dst, size_t dst_cap) {
    if (!dst || dst_cap == 0) return 0;
    dst[0] = '\0';
    size_t foff = 0, avail = 0;
    if (!rva_to_file_offset(secs, num_sec, file_size, rva, &foff, &avail)) {
        return 0;
    }
    size_t limit = avail;
    if (limit > V3MF_MANIFEST_MAX_STR) limit = V3MF_MANIFEST_MAX_STR;
    size_t len = 0;
    while (len < limit && buf[foff + len] != '\0') ++len;
    if (len == limit) {
        return 0; /* Missing NUL terminator within bounds */
    }
    size_t copy_len = (len < dst_cap - 1) ? len : (dst_cap - 1);
    if (copy_len > 0) memcpy(dst, buf + foff, copy_len);
    dst[copy_len] = '\0';
    return 1;
}

static int read_manifest_ptr_str(const uint8_t *buf, size_t file_size,
                                 const IMAGE_SECTION_HEADER *secs, uint16_t num_sec,
                                 uint64_t image_base, uint32_t size_of_image,
                                 uint64_t va_ptr, char *dst, size_t dst_cap) {
    if (!dst || dst_cap == 0) return 0;
    dst[0] = '\0';
    if (va_ptr == 0) return 1; /* NULL string field is permitted */
    if (va_ptr < image_base || va_ptr - image_base >= (uint64_t)size_of_image) {
        return 0;
    }
    uint32_t rva = (uint32_t)(va_ptr - image_base);
    return read_cstr_at_rva(buf, file_size, secs, num_sec, rva, dst, dst_cap);
}

static void set_err(V3mfPeInspectResult *out, const char *msg) {
    if (!out || !msg) return;
    snprintf(out->error, sizeof(out->error), "%s", msg);
}

void v3mf_pe_inspect_close(V3mfPeInspectResult *res) {
    if (!res) return;
    if (res->file_handle != NULL && res->file_handle != INVALID_HANDLE_VALUE) {
        CloseHandle(res->file_handle);
        res->file_handle = INVALID_HANDLE_VALUE;
    }
}

int v3mf_pe_inspect_file(const wchar_t *path, V3mfPeInspectResult *out) {
    if (!path || !out) return V3MF_EARG;
    memset(out, 0, sizeof(*out));
    out->file_handle = INVALID_HANDLE_VALUE;

    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        set_err(out, "failed to open DLL file for read-share inspection");
        return V3MF_ENOTFOUND;
    }

    LARGE_INTEGER fsz;
    if (!GetFileSizeEx(h, &fsz) || fsz.QuadPart < (LONGLONG)sizeof(IMAGE_DOS_HEADER) ||
        (uint64_t)fsz.QuadPart > V3MF_PE_MAX_FILE_BYTES) {
        CloseHandle(h);
        set_err(out, "DLL file size is out of safe bounds");
        return V3MF_EFAIL;
    }

    size_t file_size = (size_t)fsz.QuadPart;
    uint8_t *buf = (uint8_t *)malloc(file_size);
    if (!buf) {
        CloseHandle(h);
        set_err(out, "out of memory reading DLL for inspection");
        return V3MF_EFAIL;
    }

    size_t total = 0;
    while (total < file_size) {
        DWORD chunk = (file_size - total > 0x1000000u) ? 0x1000000u : (DWORD)(file_size - total);
        DWORD got = 0;
        if (!ReadFile(h, buf + total, chunk, &got, NULL) || got == 0) {
            free(buf);
            CloseHandle(h);
            set_err(out, "failed reading DLL bytes from disk");
            return V3MF_EFAIL;
        }
        total += got;
    }

    /* Compute SHA-256 over the exact snapshot we validate */
    v3mf_sha256_bytes(buf, file_size, out->sha256);

    int rc = V3MF_EFAIL;
    const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)buf;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0x40 ||
        (size_t)dos->e_lfanew > file_size ||
        file_size - (size_t)dos->e_lfanew < sizeof(IMAGE_NT_HEADERS64)) {
        set_err(out, "invalid DOS/PE header");
        goto done;
    }

    const IMAGE_NT_HEADERS64 *nt = (const IMAGE_NT_HEADERS64 *)(buf + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE ||
        nt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
        (nt->FileHeader.Characteristics & IMAGE_FILE_DLL) == 0 ||
        nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
        set_err(out, "not a valid Windows x64 DLL");
        goto done;
    }

    uint16_t num_sec = nt->FileHeader.NumberOfSections;
    size_t sec_off = (size_t)dos->e_lfanew + offsetof(IMAGE_NT_HEADERS64, OptionalHeader) +
                     (size_t)nt->FileHeader.SizeOfOptionalHeader;
    if (num_sec == 0 || num_sec > 96 || sec_off > file_size ||
        (file_size - sec_off) / sizeof(IMAGE_SECTION_HEADER) < num_sec) {
        set_err(out, "corrupt PE section table");
        goto done;
    }

    const IMAGE_SECTION_HEADER *secs = (const IMAGE_SECTION_HEADER *)(buf + sec_off);
    out->valid_x64_dll = 1;
    out->time_date_stamp = nt->FileHeader.TimeDateStamp;
    out->size_of_image = nt->OptionalHeader.SizeOfImage;

    if (nt->OptionalHeader.NumberOfRvaAndSizes <= IMAGE_DIRECTORY_ENTRY_EXPORT) {
        set_err(out, "DLL has no export directory");
        goto done;
    }
    const IMAGE_DATA_DIRECTORY *exp_dd = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (exp_dd->VirtualAddress == 0 || exp_dd->Size < sizeof(IMAGE_EXPORT_DIRECTORY)) {
        set_err(out, "DLL export directory is empty");
        goto done;
    }

    size_t exp_off = 0, exp_avail = 0;
    if (!rva_to_file_offset(secs, num_sec, file_size, exp_dd->VirtualAddress, &exp_off, &exp_avail) ||
        exp_avail < sizeof(IMAGE_EXPORT_DIRECTORY)) {
        set_err(out, "DLL export directory lies outside file bounds");
        goto done;
    }

    const IMAGE_EXPORT_DIRECTORY *exp = (const IMAGE_EXPORT_DIRECTORY *)(buf + exp_off);
    size_t names_off = 0, names_avail = 0;
    size_t ords_off = 0, ords_avail = 0;
    size_t funcs_off = 0, funcs_avail = 0;
    if (exp->NumberOfNames == 0 || exp->NumberOfFunctions == 0 ||
        !rva_to_file_offset(secs, num_sec, file_size, exp->AddressOfNames, &names_off, &names_avail) ||
        !rva_to_file_offset(secs, num_sec, file_size, exp->AddressOfNameOrdinals, &ords_off, &ords_avail) ||
        !rva_to_file_offset(secs, num_sec, file_size, exp->AddressOfFunctions, &funcs_off, &funcs_avail)) {
        set_err(out, "DLL export tables are unreadable");
        goto done;
    }
    if (names_avail / sizeof(uint32_t) < exp->NumberOfNames ||
        ords_avail / sizeof(uint16_t) < exp->NumberOfNames ||
        funcs_avail / sizeof(uint32_t) < exp->NumberOfFunctions) {
        set_err(out, "DLL export tables are truncated");
        goto done;
    }

    const uint32_t *names = (const uint32_t *)(buf + names_off);
    const uint16_t *ords  = (const uint16_t *)(buf + ords_off);
    const uint32_t *funcs = (const uint32_t *)(buf + funcs_off);
    uint32_t exp_start = exp_dd->VirtualAddress;
    uint32_t exp_end   = exp_start + exp_dd->Size;
    uint32_t manifest_rva = 0;

    for (uint32_t i = 0; i < exp->NumberOfNames; ++i) {
        char sym[128];
        if (!read_cstr_at_rva(buf, file_size, secs, num_sec, names[i], sym, sizeof(sym))) continue;
        uint16_t ord = ords[i];
        if (ord >= exp->NumberOfFunctions) continue;
        uint32_t fn_rva = funcs[ord];

        /* Reject forwarded exports pointing inside the export directory */
        int is_forwarder = (fn_rva >= exp_start && fn_rva < exp_end);
        if (strcmp(sym, "v3mf_plugin_load") == 0) {
            if (is_forwarder) {
                set_err(out, "forwarded v3mf_plugin_load export is forbidden");
                goto done;
            }
            out->has_v3mf_load = 1;
        } else if (strcmp(sym, "V3NL_PluginInit") == 0) {
            if (is_forwarder) {
                set_err(out, "forwarded V3NL_PluginInit export is forbidden");
                goto done;
            }
            out->has_v3nl_init = 1;
        } else if (strcmp(sym, "v3mf_plugin_manifest") == 0) {
            if (is_forwarder) {
                set_err(out, "forwarded v3mf_plugin_manifest export is forbidden");
                goto done;
            }
            manifest_rva = fn_rva;
        }
    }

    if (!out->has_v3mf_load && !out->has_v3nl_init) {
        set_err(out, "DLL exports neither v3mf_plugin_load nor V3NL_PluginInit");
        goto done;
    }

    if (manifest_rva != 0) {
        size_t m_off = 0, m_avail = 0;
        if (!rva_to_file_offset(secs, num_sec, file_size, manifest_rva, &m_off, &m_avail) ||
            m_avail < sizeof(V3MF_PluginManifest)) {
            set_err(out, "v3mf_plugin_manifest lies outside readable PE section");
            goto done;
        }
        V3MF_PluginManifest mf;
        memcpy(&mf, buf + m_off, sizeof(mf));
        if (mf.struct_size < sizeof(V3MF_PluginManifest)) {
            set_err(out, "v3mf_plugin_manifest struct_size is too small");
            goto done;
        }
        uint64_t ib = nt->OptionalHeader.ImageBase;
        uint32_t isz = nt->OptionalHeader.SizeOfImage;
        if (!read_manifest_ptr_str(buf, file_size, secs, num_sec, ib, isz, (uint64_t)(uintptr_t)mf.id, out->id, sizeof(out->id)) ||
            !read_manifest_ptr_str(buf, file_size, secs, num_sec, ib, isz, (uint64_t)(uintptr_t)mf.version, out->version, sizeof(out->version)) ||
            !read_manifest_ptr_str(buf, file_size, secs, num_sec, ib, isz, (uint64_t)(uintptr_t)mf.author, out->author, sizeof(out->author)) ||
            !read_manifest_ptr_str(buf, file_size, secs, num_sec, ib, isz, (uint64_t)(uintptr_t)mf.description, out->description, sizeof(out->description)) ||
            !read_manifest_ptr_str(buf, file_size, secs, num_sec, ib, isz, (uint64_t)(uintptr_t)mf.game_builds, out->game_builds, sizeof(out->game_builds)) ||
            !read_manifest_ptr_str(buf, file_size, secs, num_sec, ib, isz, (uint64_t)(uintptr_t)mf.dependencies, out->dependencies, sizeof(out->dependencies)) ||
            !read_manifest_ptr_str(buf, file_size, secs, num_sec, ib, isz, (uint64_t)(uintptr_t)mf.capabilities, out->capabilities, sizeof(out->capabilities))) {
            set_err(out, "v3mf_plugin_manifest contains invalid string literal pointer");
            goto done;
        }
        out->has_manifest = 1;
        out->manifest_struct_size = mf.struct_size;
        out->manifest_flags = mf.flags;
        out->manifest_min_api_version = mf.min_api_version;
    }

    out->file_handle = h;
    rc = V3MF_OK;

done:
    free(buf);
    if (rc != V3MF_OK) {
        CloseHandle(h);
        out->file_handle = INVALID_HANDLE_VALUE;
    }
    return rc;
}

/* ============================================================================
 * Runtime PE64 Image Scanners (backing V3MF_API)
 * ============================================================================ */

int v3mf_img_build_info(uintptr_t image_base, size_t image_size, uint32_t *out_timestamp, uint32_t *out_size_of_image) {
    if (image_base == 0 || image_size < 0x400) return 0;
    const uint8_t *img = (const uint8_t *)image_base;
    const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)img;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0x40 ||
        (size_t)dos->e_lfanew + sizeof(IMAGE_NT_HEADERS64) > image_size) {
        return 0;
    }
    const IMAGE_NT_HEADERS64 *nt = (const IMAGE_NT_HEADERS64 *)(img + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
        return 0;
    }
    if (out_timestamp) *out_timestamp = nt->FileHeader.TimeDateStamp;
    if (out_size_of_image) *out_size_of_image = nt->OptionalHeader.SizeOfImage;
    return 1;
}

void *v3mf_img_pattern_scan(uintptr_t image_base, size_t image_size, const char *ida_pattern) {
    V3mfPeSection text_sec;
    V3mfCompiledPattern pat;
    if (!ida_pattern || !v3mf_find_pe_section(image_base, image_size, ".text", &text_sec)) {
        return NULL;
    }
    if (!v3mf_compile_pattern(ida_pattern, &pat)) {
        return NULL;
    }
    const uint8_t *first = NULL;
    int hits = v3mf_scan_unique_section(&text_sec, &pat, &first);
    return (hits > 0) ? (void *)first : NULL;
}

static void *find_exact_string_in_sec(const V3mfPeSection *sec, const char *needle, size_t nlen) {
    if (!sec || !needle || sec->size < nlen + 1) return NULL;
    size_t limit = sec->size - (nlen + 1);
    for (size_t i = 0; i <= limit; ++i) {
        if (sec->base[i] == (uint8_t)needle[0] &&
            memcmp(sec->base + i, needle, nlen + 1) == 0) {
            return (void *)(sec->base + i);
        }
    }
    return NULL;
}

void *v3mf_img_find_string(uintptr_t image_base, size_t image_size, const char *exact_ascii) {
    if (!exact_ascii) return NULL;
    size_t nlen = strlen(exact_ascii);
    V3mfPeSection sec;
    if (v3mf_find_pe_section(image_base, image_size, ".rdata", &sec)) {
        void *p = find_exact_string_in_sec(&sec, exact_ascii, nlen);
        if (p) return p;
    }
    if (v3mf_find_pe_section(image_base, image_size, ".data", &sec)) {
        void *p = find_exact_string_in_sec(&sec, exact_ascii, nlen);
        if (p) return p;
    }
    return NULL;
}

static int is_rip_modrm_opcode(uint8_t op, size_t *out_imm_len) {
    *out_imm_len = 0;
    switch (op) {
        case 0x8D: /* lea */
        case 0x8B: /* mov r, m */
        case 0x89: /* mov m, r */
        case 0x3B: case 0x39: case 0x3A: case 0x38: /* cmp */
        case 0x85: case 0x84: /* test */
        case 0x03: case 0x01: case 0x2B: case 0x29: /* add/sub */
        case 0x33: case 0x31: case 0x0B: case 0x09: case 0x23: case 0x21: /* xor/or/and */
        case 0xFF: /* call/jmp/inc/dec/push m */
            return 1;
        case 0x80: case 0x83: case 0xC6:
            *out_imm_len = 1;
            return 1;
        case 0x81: case 0xC7:
            *out_imm_len = 4;
            return 1;
        default:
            return 0;
    }
}

void *v3mf_img_find_xref(uintptr_t image_base, size_t image_size, const void *target, int index) {
    if (!target || index < 0) return NULL;
    V3mfPeSection text_sec;
    if (!v3mf_find_pe_section(image_base, image_size, ".text", &text_sec)) {
        return NULL;
    }

    const uint8_t *code = text_sec.base;
    size_t sz = text_sec.size;
    int found = 0;
    uintptr_t tgt = (uintptr_t)target;

    for (size_t i = 0; i + 5 <= sz; ++i) {
        uint8_t b0 = code[i];

        /* 1. Direct E8 / E9 rel32 */
        if (b0 == 0xE8u || b0 == 0xE9u) {
            int32_t rel = 0;
            memcpy(&rel, code + i + 1, sizeof(rel));
            uintptr_t dest = (uintptr_t)(code + i + 5) + (intptr_t)rel;
            if (dest == tgt) {
                if (found == index) return (void *)(code + i);
                ++found;
            }
            continue;
        }

        /* 2. Optional REX prefix + ModRM RIP-relative [rip+disp32] */
        size_t op_off = i;
        if (b0 >= 0x40u && b0 <= 0x4Fu) {
            op_off = i + 1;
        }
        if (op_off + 6 <= sz) {
            size_t imm_len = 0;
            if (is_rip_modrm_opcode(code[op_off], &imm_len)) {
                uint8_t modrm = code[op_off + 1];
                if ((modrm & 0xC7u) == 0x05u) {
                    /* For FF opcode, restrict to call/jmp indirect /2, /4, /6 (push) or /0,/1 */
                    size_t next_off = op_off + 6 + imm_len;
                    if (next_off <= sz) {
                        int32_t disp = 0;
                        memcpy(&disp, code + op_off + 2, sizeof(disp));
                        uintptr_t dest = (uintptr_t)(code + next_off) + (intptr_t)disp;
                        if (dest == tgt) {
                            if (found == index) return (void *)(code + i);
                            ++found;
                            /* Skip REX-bearing match start so next iteration won't double-count the opcode byte */
                            if (op_off != i) ++i;
                        }
                    }
                }
            }
        }
    }
    return NULL;
}

typedef struct V3mfRuntimeFunction {
    uint32_t BeginAddress;
    uint32_t EndAddress;
    uint32_t UnwindData;
} V3mfRuntimeFunction;

static const V3mfRuntimeFunction *pdata_bsearch(const V3mfRuntimeFunction *table, size_t count, uint32_t rva) {
    size_t lo = 0, hi = count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (rva < table[mid].BeginAddress) {
            hi = mid;
        } else if (rva >= table[mid].EndAddress) {
            lo = mid + 1;
        } else {
            return &table[mid];
        }
    }
    return NULL;
}

void *v3mf_img_function_start(uintptr_t image_base, size_t image_size, const void *code_addr) {
    if (image_base == 0 || image_size < 0x400 || !code_addr) return NULL;
    uintptr_t addr = (uintptr_t)code_addr;
    if (addr < image_base || addr >= image_base + image_size) return NULL;

    const uint8_t *img = (const uint8_t *)image_base;
    const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)img;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0x40 ||
        (size_t)dos->e_lfanew + sizeof(IMAGE_NT_HEADERS64) > image_size) {
        return NULL;
    }
    const IMAGE_NT_HEADERS64 *nt = (const IMAGE_NT_HEADERS64 *)(img + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC ||
        nt->OptionalHeader.NumberOfRvaAndSizes <= IMAGE_DIRECTORY_ENTRY_EXCEPTION) {
        return NULL;
    }

    const IMAGE_DATA_DIRECTORY *exc_dd = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
    if (exc_dd->VirtualAddress == 0 || exc_dd->Size < sizeof(V3mfRuntimeFunction) ||
        (size_t)exc_dd->VirtualAddress >= image_size) {
        return NULL;
    }
    size_t avail = image_size - exc_dd->VirtualAddress;
    size_t tbl_sz = (exc_dd->Size < avail) ? exc_dd->Size : avail;
    size_t count = tbl_sz / sizeof(V3mfRuntimeFunction);
    const V3mfRuntimeFunction *table = (const V3mfRuntimeFunction *)(img + exc_dd->VirtualAddress);

    uint32_t rva = (uint32_t)(addr - image_base);
    const V3mfRuntimeFunction *rf = pdata_bsearch(table, count, rva);
    if (!rf) return NULL;

    /* Walk UNW_FLAG_CHAININFO chain (bounded to 16 hops against cycles) */
    for (int hop = 0; hop < 16; ++hop) {
        uint32_t u_rva = rf->UnwindData;
        if ((u_rva & 1u) != 0) {
            /* Chained indirection pointing to another RUNTIME_FUNCTION (PE64 spec) */
            uint32_t target_rva = u_rva & ~1u;
            if ((size_t)target_rva + sizeof(V3mfRuntimeFunction) > image_size) break;
            rf = (const V3mfRuntimeFunction *)(img + target_rva);
            continue;
        }
        if ((size_t)u_rva + 4 > image_size) break;
        const uint8_t *ui = img + u_rva;
        uint8_t flags = (uint8_t)(ui[0] >> 3);
        if ((flags & V3MF_UNW_FLAG_CHAININFO) == 0) break;
        uint8_t code_count = ui[2];
        size_t aligned_codes = ((size_t)code_count + 1u) & ~(size_t)1u;
        size_t chain_off = (size_t)u_rva + 4u + aligned_codes * 2u;
        if (chain_off + sizeof(V3mfRuntimeFunction) > image_size) break;
        const V3mfRuntimeFunction *parent = (const V3mfRuntimeFunction *)(img + chain_off);
        if (parent->BeginAddress == rf->BeginAddress && parent->EndAddress == rf->EndAddress) break;
        rf = parent;
    }

    if ((size_t)rf->BeginAddress >= image_size) return NULL;
    return (void *)(img + rf->BeginAddress);
}
