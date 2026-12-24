/* CCX_MEM_LOG -- opt-in wrapper statistics for the Windows CalculiX CPU build.
 * The 2.22 macro callers pass string literals for both file and variable.
 * A lifetime is one request from allocation to resize or free. Resizing
 * in place also closes one request and starts a new one. Counts and sizes
 * describe requests, not physical RAM, bytes copied or successful reuse.
 */
#ifndef CCX_MEMTRACE_H
#define CCX_MEMTRACE_H
#include <stdint.h>
#include <stddef.h>
#ifdef _MSC_VER
#include <intrin.h>
#endif

enum { CCXM_LEGACY = 1, CCXM_TRACE = 2 };
enum { CCXM_CALLOC, CCXM_MALLOC, CCXM_REALLOC, CCXM_FREE };
extern volatile long ccxm_mode;
int ccxm_init(void);
void ccxm_resize_begin(void);
void ccxm_event(int op, uintptr_t old, const void *now, size_t bytes,
                const char *file, int line, const char *name, int skipped);

static inline int ccxm_get_flags(void) {
    /* One acquire load on the normal GCC path, no clock, heap or lock. */
#ifdef _MSC_VER
    long f = _InterlockedCompareExchange(&ccxm_mode, 0, 0);
#else
    long f = __atomic_load_n(&ccxm_mode, __ATOMIC_ACQUIRE);
#endif
    return f < 0 ? ccxm_init() : (int)f;
}

#ifdef CCXM_IMPLEMENTATION
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <io.h>
#include <fcntl.h>

/* Bounded, zero-filled, separate from the allocator under study. */
#ifndef CCXM_MAX_SITES
#define CCXM_MAX_SITES 16384u
#endif
#ifndef CCXM_MAX_BLOCKS
#define CCXM_MAX_BLOCKS 32768u
#endif
#define CCXM_BUCKETS 8192u
typedef unsigned long long ccxm_u64;

typedef struct ccxm_site {
    struct ccxm_site *next;
    const char *file, *name;
    int line, op;
    ccxm_u64 calls, requested, largest, released;
    ccxm_u64 live_bytes, peak_bytes, live_blocks, peak_blocks;
    ccxm_u64 closed, age_ticks, longest;
    ccxm_u64 grow, shrink, same, moved, moved_payload, resize_null, resize_zero;
    ccxm_u64 failed, skipped, unknown_old;
} ccxm_site;

typedef struct ccxm_block {
    struct ccxm_block *next;
    uintptr_t address;
    ccxm_site *origin;
    size_t bytes;
    ccxm_u64 born;
} ccxm_block;

typedef struct {
    FILE *stream;
    ccxm_u64 hz, live_bytes, peak_bytes, live_blocks, peak_blocks;
    ccxm_u64 dropped_sites, dropped_blocks, unexpected_reuse, unknown_old;
    size_t nsites, nblocks;
    ccxm_site *site_map[CCXM_BUCKETS], sites[CCXM_MAX_SITES], overflow;
    ccxm_block *block_map[CCXM_BUCKETS], *recycled, blocks[CCXM_MAX_BLOCKS];
} ccxm_job;

static INIT_ONCE ccxm_once = INIT_ONCE_STATIC_INIT;
static SRWLOCK ccxm_lock = SRWLOCK_INIT;
static ccxm_job *ccxm_data;
volatile long ccxm_mode = -1;
extern int log_realloc;

static void ccxm_finish(void) {
    static const char *const ops[] = {"calloc", "malloc", "realloc", "free", "overflow"};
    ccxm_job *job;
    size_t i;
    FILE *out;
    int bad;
    AcquireSRWLockExclusive(&ccxm_lock);
    job = ccxm_data;
    ccxm_data = NULL;
    ReleaseSRWLockExclusive(&ccxm_lock);
    if (!job) return;
    out = job->stream;
    fprintf(out, "# ccx_mem_v1\tpid=%lu\tpeak_bytes=%llu\tpeak_blocks=%llu"
                 "\tlive_bytes=%llu\tlive_blocks=%llu\tunknown_old=%llu"
                 "\tdropped_sites=%llu\tdropped_blocks=%llu\tunexpected_reuse=%llu\n",
            (unsigned long)GetCurrentProcessId(), job->peak_bytes, job->peak_blocks,
            job->live_bytes, job->live_blocks, job->unknown_old, job->dropped_sites,
            job->dropped_blocks, job->unexpected_reuse);
    fputs("operation\tfile\tline\tvariable\tcalls\trequested_bytes\tmax_request_bytes"
          "\treleased_bytes\tlive_bytes\tpeak_bytes\tlive_blocks\tpeak_blocks"
          "\tclosed_blocks\tmean_lifetime_us\tmax_lifetime_us"
          "\tgrow_calls\tshrink_calls\tsame_size_calls\tmoved_calls\tmoved_payload_bytes"
          "\tresize_null_calls\tresize_zero_calls\tfailed_calls\tskipped_calls\tunknown_old\n", out);
    for (i = 0; i < job->nsites + (job->dropped_sites != 0); ++i) {
        ccxm_site *s = i < job->nsites ? &job->sites[i] : &job->overflow;
        double us = job->hz ? 1000000.0 / (double)job->hz : 0.0;
        fprintf(out, "%s\t%s\t%d\t%s\t%llu\t%llu\t%llu\t%llu\t%llu\t%llu\t%llu\t%llu"
                     "\t%llu\t%.3f\t%.3f\t%llu\t%llu\t%llu\t%llu\t%llu\t%llu\t%llu\t%llu\t%llu\t%llu\n",
                ops[s->op], s->file, s->line, s->name, s->calls, s->requested,
                s->largest, s->released, s->live_bytes, s->peak_bytes, s->live_blocks,
                s->peak_blocks, s->closed, s->closed ? s->age_ticks * us / s->closed : 0.0,
                s->longest * us, s->grow, s->shrink, s->same, s->moved, s->moved_payload,
                s->resize_null, s->resize_zero, s->failed, s->skipped, s->unknown_old);
    }
    if (!ferror(out)) fputs("# end\n", out);
    bad = fflush(out) != 0 || ferror(out);
    if (out != stderr) {
        if (fclose(out)) bad = 1;
        if (bad) fputs("CCX_MEM_LOG: incomplete output\n", stderr);
    }
    VirtualFree(job, 0, MEM_RELEASE);
}

static FILE *ccxm_open(const wchar_t *path) {
    HANDLE h;
    int fd;
    FILE *out;
    if (path[0] == L'-' && !path[1]) return stderr;
    h = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_NEW,
                    FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    fd = _open_osfhandle((intptr_t)h, _O_WRONLY | _O_BINARY);
    if (fd == -1) { CloseHandle(h); return NULL; }
    out = _fdopen(fd, "wb");
    if (!out) _close(fd);
    return out;
}

static BOOL CALLBACK ccxm_configure(PINIT_ONCE token, PVOID param, PVOID *context) {
    const char *legacy = getenv("CCX_LOG_ALLOC");
    int flags;
    DWORD length;
    (void)token; (void)param; (void)context;
    log_realloc = legacy ? atoi(legacy) : 0;
    flags = log_realloc == 1 ? CCXM_LEGACY : 0;
    length = GetEnvironmentVariableW(L"CCX_MEM_LOG", NULL, 0);
    if (length > 1 && length <= 32768) {
        wchar_t *path = (wchar_t *)malloc(length * sizeof(wchar_t));
        if (path && GetEnvironmentVariableW(L"CCX_MEM_LOG", path, length) == length - 1
                 && !(path[0] == L'0' && !path[1])) {
            ccxm_job *job = (ccxm_job *)VirtualAlloc(NULL, sizeof(*job),
                                MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
            if (job && !atexit(ccxm_finish) && (job->stream = ccxm_open(path)) != NULL) {
                LARGE_INTEGER hz;
                job->hz = QueryPerformanceFrequency(&hz) ? (ccxm_u64)hz.QuadPart : 0;
                job->overflow.op = 4;
                job->overflow.file = job->overflow.name = "?";
                ccxm_data = job;
                flags |= CCXM_TRACE;
            } else {
                if (job) VirtualFree(job, 0, MEM_RELEASE);
                fputs("CCX_MEM_LOG disabled: need a new writable file and memory\n", stderr);
            }
        }
        free(path);
    }
#ifdef _MSC_VER
    _InterlockedExchange(&ccxm_mode, flags);
#else
    __atomic_store_n(&ccxm_mode, flags, __ATOMIC_RELEASE);
#endif
    return TRUE;
}

int ccxm_init(void) {
    DWORD last = GetLastError();
    int saved = errno;
    int flags = InitOnceExecuteOnce(&ccxm_once, ccxm_configure, NULL, NULL)
              ? ccxm_get_flags() : 0;
    errno = saved;
    SetLastError(last);
    return flags;
}

static ccxm_site *ccxm_find_site(ccxm_job *job, int op, const char *file,
                                  int line, const char *name) {
    size_t h = ((unsigned)line * 33u + (unsigned)op) % CCXM_BUCKETS;
    ccxm_site *s;
    for (s = job->site_map[h]; s; s = s->next) {
        if (s->op == op && s->line == line &&
            (s->file == file || !strcmp(s->file, file)) &&
            (s->name == name || !strcmp(s->name, name))) return s;
    }
    if (job->nsites == CCXM_MAX_SITES) {
        ++job->dropped_sites;
        return &job->overflow;
    }
    s = &job->sites[job->nsites++];
    s->file = file; s->name = name; s->op = op; s->line = line;
    s->next = job->site_map[h];
    job->site_map[h] = s;
    return s;
}

static ccxm_block **ccxm_lookup(ccxm_job *job, uintptr_t address) {
    size_t h = ((address >> 4) ^ (address >> 17)) % CCXM_BUCKETS;
    ccxm_block **link = &job->block_map[h];
    while (*link && (*link)->address != address) link = &(*link)->next;
    return link;
}

static void ccxm_retire(ccxm_job *job, ccxm_block **link, ccxm_u64 tick) {
    ccxm_block *b = *link;
    ccxm_site *s = b->origin;
    ccxm_u64 age = tick >= b->born ? tick - b->born : 0;
    s->age_ticks += age;
    if (age > s->longest) s->longest = age;
    ++s->closed;
    --s->live_blocks; s->live_bytes -= b->bytes;
    --job->live_blocks; job->live_bytes -= b->bytes;
    *link = b->next;
    b->next = job->recycled;
    job->recycled = b;
}

static void ccxm_add(ccxm_job *job, ccxm_site *s, uintptr_t address,
                     size_t bytes, ccxm_u64 tick) {
    ccxm_block **link = ccxm_lookup(job, address);
    ccxm_block *b;
    if (*link) {
        /* A non-wrapper free can leave a stale entry. Mark incomplete coverage. */
        ++job->unexpected_reuse;
        ccxm_retire(job, link, tick);
    }
    if (job->recycled) {
        b = job->recycled;
        job->recycled = b->next;
    } else if (job->nblocks < CCXM_MAX_BLOCKS) {
        b = &job->blocks[job->nblocks++];
    } else {
        ++job->dropped_blocks;
        return;
    }
    b->address = address; b->bytes = bytes; b->origin = s; b->born = tick;
    b->next = *link; *link = b;
    ++s->live_blocks; s->live_bytes += bytes;
    ++job->live_blocks; job->live_bytes += bytes;
    if (s->live_blocks > s->peak_blocks) s->peak_blocks = s->live_blocks;
    if (s->live_bytes > s->peak_bytes) s->peak_bytes = s->live_bytes;
    if (job->live_blocks > job->peak_blocks) job->peak_blocks = job->live_blocks;
    if (job->live_bytes > job->peak_bytes) job->peak_bytes = job->live_bytes;
}

/* Free is recorded before handing the address back to the CRT. Realloc
 * needs the lock through its return so a concurrently reused address cannot
 * be mistaken for the old block. Ordinary malloc/calloc run outside the lock. */
void ccxm_resize_begin(void) {
    DWORD last = GetLastError();
    int saved = errno;
    AcquireSRWLockExclusive(&ccxm_lock);
    errno = saved;
    SetLastError(last);
}

void ccxm_event(int op, uintptr_t old, const void *now, size_t bytes,
                const char *file, int line, const char *name, int skipped) {
    DWORD last = GetLastError();
    int saved = errno;
    ccxm_job *job;
    ccxm_site *s;
    ccxm_u64 tick;
    LARGE_INTEGER qpc;
    if (op != CCXM_REALLOC) AcquireSRWLockExclusive(&ccxm_lock);
    job = ccxm_data;
    if (!job) goto done;
    s = ccxm_find_site(job, op, file, line, name);
    ++s->calls;
    if (skipped) { ++s->skipped; goto done; }
    if (op == CCXM_REALLOC) {
        if (!old) ++s->resize_null;
        if (!bytes) ++s->resize_zero;
    }
    if (!now && op != CCXM_FREE && !(op == CCXM_REALLOC && !bytes)) {
        ++s->failed; /* In particular, failed realloc leaves old storage intact. */
        goto done;
    }
    tick = QueryPerformanceCounter(&qpc) ? (ccxm_u64)qpc.QuadPart : 0;
    if (old) {
        ccxm_block **link = ccxm_lookup(job, old);
        if (*link) {
            size_t before = (*link)->bytes;
            s->released += before;
            if (op == CCXM_REALLOC && bytes) {
                if (bytes > before) ++s->grow;
                else if (bytes < before) ++s->shrink;
                else ++s->same;
                if ((uintptr_t)now != old) {
                    ++s->moved;
                    s->moved_payload += bytes < before ? bytes : before;
                }
            }
            ccxm_retire(job, link, tick);
        } else {
            ++s->unknown_old;
            ++job->unknown_old;
        }
    }
    if (now) {
        s->requested += bytes;
        if (bytes > s->largest) s->largest = bytes;
        ccxm_add(job, s, (uintptr_t)now, bytes, tick);
    }
done:
    ReleaseSRWLockExclusive(&ccxm_lock);
    errno = saved;
    SetLastError(last);
}

#endif /* CCXM_IMPLEMENTATION */
#endif /* CCX_MEMTRACE_H */
