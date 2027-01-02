/* SPDX-License-Identifier: MIT
 * Standalone offline unit tests for v3mf.memory.v1.
 * Must compile and link WITHOUT -lpsapi (dynamic K32/psapi resolution only).
 */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/memory_diag.c"

static V3MF_Memory g_abi_table;

static const void *abi_lookup(const char *name) {
    return (name && strcmp(name, V3MF_MEMORY_SERVICE) == 0) ? &g_abi_table : NULL;
}

static int mem_ascii_ieq(const char *a, const char *b) {
    if (!a || !b) return 0;
    while (*a && *b) {
        unsigned char ca = (unsigned char)*a++;
        unsigned char cb = (unsigned char)*b++;
        if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb - 'A' + 'a');
        if (ca != cb) return 0;
    }
    return *a == '\0' && *b == '\0';
}

/* Verify our own compiled test executable has ZERO static import of psapi.dll. */
static void assert_no_static_psapi_import(void) {
    uintptr_t base = (uintptr_t)GetModuleHandleW(NULL);
    assert(base != 0);
    const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)base;
    assert(dos->e_magic == IMAGE_DOS_SIGNATURE);
    const IMAGE_NT_HEADERS64 *nt = (const IMAGE_NT_HEADERS64 *)(base + (size_t)dos->e_lfanew);
    assert(nt->Signature == IMAGE_NT_SIGNATURE);
    const IMAGE_DATA_DIRECTORY *imp_dd = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (imp_dd->VirtualAddress == 0 || imp_dd->Size < sizeof(IMAGE_IMPORT_DESCRIPTOR)) return;

    const IMAGE_IMPORT_DESCRIPTOR *desc = (const IMAGE_IMPORT_DESCRIPTOR *)(base + imp_dd->VirtualAddress);
    for (; desc->Name != 0; ++desc) {
        const char *dll = (const char *)(base + desc->Name);
        assert(!mem_ascii_ieq(dll, "psapi.dll"));
    }
}

static void test_abi_and_live_query(void) {
    V3MF_API api;
    memset(&api, 0, sizeof(api));
    api.struct_size = (uint32_t)sizeof(api);
    api.get_service = abi_lookup;

    assert(v3mf_memory_service() == NULL);
    v3mf_memory_start(&api);

    const V3MF_Memory *m = v3mf_memory_service();
    assert(m != NULL && v3mf_memory_valid(m));
    g_abi_table = *m;
    assert(v3mf_memory_get(&api) == &g_abi_table);

    --g_abi_table.struct_size;
    assert(v3mf_memory_get(&api) == NULL);
    g_abi_table.struct_size = (uint32_t)sizeof(g_abi_table) + 8u;
    assert(v3mf_memory_get(&api) == &g_abi_table);
    g_abi_table.struct_size = (uint32_t)sizeof(g_abi_table);
    g_abi_table.abi_version = 2u;
    assert(v3mf_memory_get(&api) == NULL);
    g_abi_table.abi_version = V3MF_MEMORY_VERSION;

    /* Invalid out pointer / struct_size. */
    V3MF_MemoryStats bad;
    memset(&bad, 0, sizeof(bad));
    assert(m->query_process(NULL) == V3MF_EARG);
    assert(m->query_process(&bad) == V3MF_EARG);
    bad.struct_size = (uint32_t)(sizeof(V3MF_MemoryStats) - 1u);
    assert(m->query_process(&bad) == V3MF_EARG);

    /* Real process memory query works completely independently of v3_memory. */
    V3MF_MemoryStats s1;
    memset(&s1, 0, sizeof(s1));
    s1.struct_size = (uint32_t)sizeof(s1);
    assert(m->query_process(&s1) == V3MF_OK);
    assert(s1.struct_size == sizeof(V3MF_MemoryStats));
    assert(s1.working_set_bytes > 0u);
    assert(s1.peak_working_set_bytes >= s1.working_set_bytes);
    assert(s1.private_bytes > 0u);
    assert(s1.pagefile_bytes > 0u);
    assert(g_mem.resolver_source == 1 || g_mem.resolver_source == 2);

    /* Allocate and touch 4 MiB private memory and re-query. */
    size_t chunk_sz = 4u * 1024u * 1024u;
    uint8_t *buf = (uint8_t *)VirtualAlloc(NULL, chunk_sz, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    assert(buf != NULL);
    for (size_t i = 0; i < chunk_sz; i += 4096u) {
        buf[i] = (uint8_t)(i & 0xFFu);
    }
    V3MF_MemoryStats s2;
    memset(&s2, 0, sizeof(s2));
    s2.struct_size = (uint32_t)sizeof(s2);
    assert(m->query_process(&s2) == V3MF_OK);
    assert(s2.working_set_bytes > 0u && s2.private_bytes > 0u);
    VirtualFree(buf, 0, MEM_RELEASE);

    v3mf_memory_stop();
    assert(v3mf_memory_service() == NULL);
    assert(m->query_process(&s2) == V3MF_EBUSY);
}

typedef struct CustomProviderState {
    int fail;
    int calls;
} CustomProviderState;

static int fake_provider(V3MF_MemoryStats *out, void *ctx) {
    CustomProviderState *st = (CustomProviderState *)ctx;
    ++st->calls;
    if (st->fail) return V3MF_EFAIL;
    out->page_fault_count = 42u;
    out->private_bytes = 123456789ull;
    out->working_set_bytes = 987654321ull;
    out->peak_working_set_bytes = 999999999ull;
    out->pagefile_bytes = 123456789ull;
    return V3MF_OK;
}

static DWORD WINAPI stress_worker(LPVOID param) {
    const V3MF_Memory *m = (const V3MF_Memory *)param;
    for (int i = 0; i < 200; ++i) {
        V3MF_MemoryStats st;
        memset(&st, 0, sizeof(st));
        st.struct_size = (uint32_t)sizeof(st);
        assert(m->query_process(&st) == V3MF_OK);
        assert(st.working_set_bytes > 0u);
    }
    return 0;
}

static void test_provider_and_concurrency(void) {
    v3mf_memory_start(NULL);
    const V3MF_Memory *m = v3mf_memory_service();
    assert(m != NULL);

    CustomProviderState cps = {0, 0};
    v3mf_memory_set_provider(fake_provider, &cps);

    V3MF_MemoryStats st;
    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    assert(m->query_process(&st) == V3MF_OK);
    assert(cps.calls == 1);
    assert(st.page_fault_count == 42u && st.private_bytes == 123456789ull &&
           st.working_set_bytes == 987654321ull && st.peak_working_set_bytes == 999999999ull);

    cps.fail = 1;
    assert(m->query_process(&st) == V3MF_EFAIL);

    /* Clear provider and run multi-threaded live queries. */
    v3mf_memory_set_provider(NULL, NULL);
    HANDLE threads[4];
    for (int i = 0; i < 4; ++i) {
        threads[i] = CreateThread(NULL, 0, stress_worker, (LPVOID)m, 0, NULL);
        assert(threads[i] != NULL);
    }
    assert(WaitForMultipleObjects(4u, threads, TRUE, 10000u) == WAIT_OBJECT_0);
    for (int i = 0; i < 4; ++i) CloseHandle(threads[i]);

    v3mf_memory_stop();
}

int main(void) {
    assert_no_static_psapi_import();
    test_abi_and_live_query();
    test_provider_and_concurrency();
    printf("test_memory_diag: ALL PASSED\n");
    return 0;
}
