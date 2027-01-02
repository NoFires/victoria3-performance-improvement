/* SPDX-License-Identifier: MIT
 * A local, manually replaced snapshot, independent of read marks. Only
 * include observations from the first active log onwards. No plain text
 * from the game is written. Never accept file data as indexes or paths.
 */
#include "errors.h"
#include <bcrypt.h>
#include <stdlib.h>
#include <stddef.h>
#include <wchar.h>

typedef struct {
    unsigned char key[32];
    uint32_t kind, reserved;
    uint64_t count;
} Signature;
typedef struct {
    unsigned char checksum[32];
    char magic[8];
    SYSTEMTIME saved;
    uint32_t size, reserved;
    Signature rows[];
} Baseline;

static int digest(void *bytes, size_t n, unsigned char result[32]) {
    return BCryptHash(BCRYPT_SHA256_ALG_HANDLE,NULL,0,bytes,(ULONG)n,result,32) >= 0;
}

static int signature(const SeEntry *e, unsigned char key[32]) {
    unsigned char buf[SE_RECORD + 128];
    size_t a = strlen(e->source)+1, b = strlen(e->text);
    if (a+b > sizeof(buf)) return 0;
    memcpy(buf,e->source,a);
    memcpy(buf+a,e->text,b);
    return digest(buf,a+b,key);
}

static int compare_keys(const void *a, const void *b) {
    return memcmp(((const Signature *)a)->key, ((const Signature *)b)->key,32);
}

static int compare_changes(const void *a, const void *b) {
    const SeChange *x = a, *y = b;
    if (!x->before != !y->before) return x->before ? 1 : -1;
    if (x->now != y->now) return x->now > y->now ? -1 : 1;
    return (int)x->id - (int)y->id;
}

static int store_snapshot(const wchar_t *dir, const wchar_t *path, Baseline *base, const SeStore *s) {
    memcpy(base->magic,"V3SE0001",8);
    GetLocalTime(&base->saved);
    for (uint32_t i=1; i<=s->count; ++i) {
        const SeEntry *e = &s->entries[i];
        if (!e->current) continue;
        Signature *row = &base->rows[base->size++];
        if (!signature(e,row->key)) return 0;
        row->kind = s->buckets[e->group].kind;
        row->count = e->current;
    }
    qsort(base->rows,base->size,sizeof(Signature),compare_keys);
    DWORD n = (DWORD)(sizeof(*base)+base->size*sizeof(Signature)), wrote = 0;
    if (!digest(base->magic,n-32,base->checksum)) return 0;

    wchar_t name[96], tmp[SE_PATH];
    swprintf(name,96,L"script-errors-%lu-%llu.tmp",GetCurrentProcessId(),GetTickCount64());
    if (!se_join(tmp,dir,name) || !se_local_path(tmp,1)) return 0;
    HANDLE h = CreateFileW(tmp,GENERIC_WRITE,0,NULL,CREATE_NEW,FILE_FLAG_OPEN_REPARSE_POINT,NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    int ok = WriteFile(h,base,n,&wrote,NULL) && wrote == n && FlushFileBuffers(h);
    CloseHandle(h);
    if (ok && se_local_path(path,1) && MoveFileExW(tmp,path,MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
        return 1;
    DeleteFileW(tmp);
    return 0;
}

static int load_snapshot(const wchar_t *path, Baseline *base, DWORD cap) {
    HANDLE h = CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    BY_HANDLE_FILE_INFORMATION st;
    DWORD n = 0;
    int ok = GetFileInformationByHandle(h,&st) && !st.nFileSizeHigh && st.nFileSizeLow <= cap &&
             !(st.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) &&
             ReadFile(h,base,st.nFileSizeLow,&n,NULL) && n == st.nFileSizeLow;
    CloseHandle(h);
    unsigned char checksum[32];
    FILETIME time;
    if (!ok || n < sizeof(*base) || memcmp(base->magic,"V3SE0001",8) ||
        base->size > SE_MAX || n != sizeof(*base)+base->size*sizeof(Signature) ||
        !SystemTimeToFileTime(&base->saved,&time) || !digest(base->magic,n-32,checksum) ||
        memcmp(checksum,base->checksum,32)) return 0;
    uint64_t sum = 0;
    for (uint32_t i=0; i<base->size; ++i) {
        const Signature *r = &base->rows[i];
        if (r->kind >= SE_KINDS || !r->count || r->count > UINT64_MAX - sum ||
            (i && compare_keys(r-1,r) >= 0)) return 0;
        sum += r->count;
    }
    return 1;
}

static int compare_snapshot(SeComparison *out, Baseline *base, const SeStore *s) {
    out->saved = base->saved;
    for (uint32_t i=0; i<base->size; ++i) out->before += base->rows[i].count;
    for (uint32_t i=1; i<=s->count; ++i) {
        const SeEntry *e = &s->entries[i];
        if (!e->current) continue;
        Signature key;
        if (!signature(e,key.key)) return 0;
        Signature *r = bsearch(&key,base->rows,base->size,sizeof(Signature),compare_keys);
        SeChange *change = &out->items[out->count++];
        *change = (SeChange){r ? r->count : 0,e->current,i};
        out->now += e->current;
        if (r) {
            ++out->recurring;
            r->count = 0; /* consumed only in this in-memory copy */
        } else ++out->added;
    }
    for (uint32_t i=0; i<base->size; ++i) if (base->rows[i].count) {
        ++out->absent;
        ++out->missing[base->rows[i].kind];
    }
    qsort(out->items,out->count,sizeof(SeChange),compare_changes);
    return 1;
}

const char *se_baseline(const wchar_t *framework, const SeStore *s, const SeReader *r,
                        SeComparison *out, int create) {
    memset(out,0,sizeof(*out));
    if (!r->active_seen || r->backlog || r->waiting)
        return "请等到活动日志追赶完成";
    if (r->gaps || s->invalid || s->dropped)
        return "日志有缺口或丢弃记录，本次无法可靠比较";
    if (r->parser.fill || r->parser.active || r->parser.bad_line)
        return "最后一条日志尚未完整，请稍后重试";
    wchar_t path[SE_PATH];
    if (!se_join(path,framework,L"script-errors-baseline.v1") || !se_local_path(path,1))
        return "基线路径不可用";
    DWORD cap = sizeof(Baseline)+SE_MAX*sizeof(Signature);
    Baseline *base = calloc(1,cap);
    if (!base) return "基线缓冲区分配失败";
    const char *error = NULL;
    if (create) {
        if (!store_snapshot(framework,path,base,s)) error = "保存基线失败，请检查写入权限";
    } else if (!load_snapshot(path,base,cap)) error = "基线缺失或无效，请先保存基线";
    else if (!compare_snapshot(out,base,s)) error = "计算基线摘要失败";
    free(base);
    return error;
}
