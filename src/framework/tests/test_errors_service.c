/* SPDX-License-Identifier: MIT
 * Exercise a reader during publication without launching the game.
 */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include "../plugins/v3mf-script-errors/service.c"

static SeStore model;
static SeReader reader;
static volatile LONG stop, samples;

static DWORD WINAPI observe(void *arg) {
    const V3MF_Errors *service = arg;
    while (!InterlockedCompareExchange(&stop,0,0)) {
        V3MF_ErrorSummary s = {.struct_size=sizeof(s)};
        int rc = service->summary(&s);
        if (rc == V3MF_EBUSY) continue;
        assert(rc == V3MF_OK && s.revision && s.distinct == SE_MAX);
        V3MF_ErrorEntry page[V3MF_ERRORS_MAX_PAGE];
        uint32_t n = 99;
        rc = service->read(s.revision,1,page,V3MF_ERRORS_MAX_PAGE,sizeof(*page),&n);
        if (rc == V3MF_EBUSY) { assert(!n); continue; }
        assert(rc == V3MF_OK && n == V3MF_ERRORS_MAX_PAGE);
        assert(page[0].records + SE_MAX-1 + s.untracked == s.records);
        assert(page[0].records == s.kinds[V3MF_ERROR_SCOPE].records);
        assert(page[0].id == 1 && page[0].file_id == 2 && page[0].second_file_id == 1);
        assert(page[0].line == 17 && page[n-1].id == n);
        InterlockedIncrement(&samples);
    }
    return 0;
}

int main(void) {
    const V3MF_Errors *service = &se_errors_service;
    model.buckets[1] = (SeGroup){SE_SCOPE,1,2};
    model.buckets[2] = (SeGroup){SE_TRIGGER,0,0};
    model.count = SE_MAX;
    model.dropped = 3;
    model.total = SE_MAX+model.dropped;
    model.summaries = 7;
    reader.gaps = 1;
    reader.waiting = reader.full_at_start = reader.backlog = 1;
    for (unsigned i=1; i<=SE_MAX; ++i)
        model.entries[i] = (SeEntry){.total=1,.group=2,.last_seq=i};
    model.entries[1] = (SeEntry){.total=1,.group=1,.line=17,.line_file=2,.current=1,.last_seq=1};
    assert(se_publish_stats(&model,&reader,0));
    HANDLE observer = CreateThread(NULL,0,observe,(void *)service,0,NULL);
    assert(observer);
    for (int i=0; i<1000 && !InterlockedCompareExchange(&samples,0,0); ++i) Sleep(1);
    assert(InterlockedCompareExchange(&samples,0,0));
    for (int i=0; i<100; ++i) {
        ++model.entries[1].current;
        ++model.entries[1].total;
        model.entries[1].last_seq = ++model.total;
        assert(se_publish_stats(&model,&reader,0));
    }
    InterlockedExchange(&stop,1);
    assert(WaitForSingleObject(observer,5000)==WAIT_OBJECT_0);
    CloseHandle(observer);
    V3MF_ErrorSummary s = {.struct_size=sizeof(s)};
    assert(!service->summary(&s) && s.revision==101 && s.current==101 && s.untracked==3);
    assert(s.flags==(V3MF_ERRORS_HISTORY_FULL | V3MF_ERRORS_WAITING | V3MF_ERRORS_CATCHING_UP | V3MF_ERRORS_PARTIAL));
    assert(s.filter_summaries==7 && s.unread==SE_MAX+100 && s.kinds[V3MF_ERROR_TRIGGER].distinct==SE_MAX-1);
    uint64_t total = 0;
    for (uint32_t start=1; start<=s.distinct;) {
        V3MF_ErrorEntry page[V3MF_ERRORS_MAX_PAGE];
        uint32_t n;
        assert(!service->read(s.revision,start,page,V3MF_ERRORS_MAX_PAGE,sizeof(*page),&n));
        assert(n>0 && n<=V3MF_ERRORS_MAX_PAGE);
        for (uint32_t j=0; j<n; ++j) {
            assert(page[j].id==start+j && page[j].struct_size==sizeof(*page));
            total += page[j].records;
        }
        start += n;
    }
    assert(total+s.untracked==s.records);
    model.entries[1].seen = 101;
    assert(se_publish_stats(&model,&reader,1));
    assert(!se_publish_stats(&model,&reader,1));
    assert(!service->summary(&s) && s.unread==SE_MAX-1 && s.revision==102);
    printf("PASS errors service: 32768 entries, 512 pages, 102 revisions, %ld reads, %zu bytes\n",
           samples,sizeof(model)+sizeof(latest)+sizeof(entries));
    return 0;
}
