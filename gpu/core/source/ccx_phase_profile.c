/* Optional inclusive phase timings; no solver parameters or arithmetic changed. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <io.h>
#include <fcntl.h>
#include "ccx_phase_profile.h"

static INIT_ONCE init_once = INIT_ONCE_STATIC_INIT;
static SRWLOCK output_lock = SRWLOCK_INIT;
static LARGE_INTEGER timer_frequency, origin;
static FILE *phase_file;
static int reduction_threads;
static long long reduction_min_items = 32768;

static BOOL CALLBACK initialize(PINIT_ONCE once, PVOID param, PVOID *context) {
    wchar_t file_name[32768];
    DWORD length;
    const char *value;
    (void)once; (void)param; (void)context;
    QueryPerformanceFrequency(&timer_frequency);
    QueryPerformanceCounter(&origin);
    value = getenv("CCX_REDUCTION_THREADS");
    if (value) {
        reduction_threads = atoi(value);
        if (reduction_threads < 1 || reduction_threads > 32) {
            fprintf(stderr, "CCX_REDUCTION_THREADS must be in 1..32\n");
            ExitProcess(222);
        }
    }
    value = getenv("CCX_REDUCTION_MIN_ITEMS");
    if (value) {
        char *end;
        reduction_min_items = strtoll(value, &end, 10);
        if (*end || reduction_min_items < 0) {
            fprintf(stderr, "CCX_REDUCTION_MIN_ITEMS must be a nonnegative integer\n");
            ExitProcess(222);
        }
    }
    length = GetEnvironmentVariableW(L"CCX_PHASE_LOG", file_name, 32768);
    if (length >= 32768) ExitProcess(222);
    if (length) {
        HANDLE output = CreateFileW(file_name, GENERIC_WRITE, FILE_SHARE_READ, NULL,
                                    CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        int descriptor;
        if (output == INVALID_HANDLE_VALUE) {
            fprintf(stderr, "CCX_PHASE_LOG must name a new file; existing files and aliases are never modified (Windows error %lu)\n", (unsigned long)GetLastError());
            ExitProcess(222);
        }
        /* Transfer this exact CREATE_NEW handle to the CRT. Never reopen by
         * pathname: an existing input or hardlink/symlink alias must be safe. */
        descriptor = _open_osfhandle((intptr_t)output, _O_WRONLY | _O_BINARY);
        if (descriptor == -1) {
            CloseHandle(output);
            fprintf(stderr, "Cannot transfer CCX_PHASE_LOG handle\n");
            ExitProcess(222);
        }
        phase_file = _fdopen(descriptor, "wb");
        if (!phase_file) {
            _close(descriptor);
            fprintf(stderr, "Cannot create CCX_PHASE_LOG stream\n");
            ExitProcess(222);
        }
    }
    return TRUE;
}

static void ensure_initialized(void) {
    if (!InitOnceExecuteOnce(&init_once, initialize, NULL, NULL)) ExitProcess(222);
}

static double elapsed_now(void) {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return (double)(now.QuadPart - origin.QuadPart) / (double)timer_frequency.QuadPart;
}

CCXPhaseScope ccx_phase_enter(const char *name) {
    CCXPhaseScope scope;
    ensure_initialized();
    scope.name = name;
    scope.enabled = phase_file != NULL;
    scope.started = scope.enabled ? elapsed_now() : 0.;
    scope.thread_id = scope.enabled ? GetCurrentThreadId() : 0;
    return scope;
}

void ccx_phase_leave(CCXPhaseScope *scope) {
    double finished;
    if (!scope->enabled) return;
    finished = elapsed_now();
    AcquireSRWLockExclusive(&output_lock);
    fprintf(phase_file, "{\"phase\":\"%s\",\"start_s\":%.9f,\"end_s\":%.9f,\"elapsed_s\":%.9f,\"thread\":%lu,\"inclusive\":true}\n",
            scope->name, scope->started, finished, finished - scope->started, scope->thread_id);
    fflush(phase_file);
    ReleaseSRWLockExclusive(&output_lock);
}

int ccx_reduction_threads(int original_threads) {
    ensure_initialized();
    return reduction_threads > 0 ? reduction_threads : (original_threads > 0 ? original_threads : 1);
}

int ccx_reduction_parallel(long long items) {
    ensure_initialized();
    return items >= reduction_min_items;
}


void ccx_phase_accumulate(CCXPhaseAccumulator *total, const CCXPhaseScope *sample) {
    if (!sample->enabled) return;
    if (total->samples == 0) {
        total->started = sample->started;
        total->thread_id = sample->thread_id;
    }
    total->elapsed += elapsed_now() - sample->started;
    ++total->samples;
}

void ccx_phase_emit_accumulator(const CCXPhaseAccumulator *total) {
    double finished;
    if (!phase_file || total->samples == 0) return;
    finished = elapsed_now();
    AcquireSRWLockExclusive(&output_lock);
    fprintf(phase_file, "{\"phase\":\"%s\",\"start_s\":%.9f,\"end_s\":%.9f,\"elapsed_s\":%.9f,\"thread\":%lu,\"inclusive\":true,\"aggregation\":\"sum_of_samples\",\"sample_count\":%lld}\n",
            total->name, total->started, finished, total->elapsed,
            total->thread_id, total->samples);
    fflush(phase_file);
    ReleaseSRWLockExclusive(&output_lock);
}

/* Caller measured a contiguous CPU portion of an enclosing GPU service API.
 * Emit its real duration as an interval, not a sum-of-samples envelope. */
void ccx_phase_emit_known_span(const char *name,double started,double duration,unsigned long thread_id){
 if(!phase_file||duration<0.)return;
 AcquireSRWLockExclusive(&output_lock);
 fprintf(phase_file,"{\"phase\":\"%s\",\"start_s\":%.9f,\"end_s\":%.9f,\"elapsed_s\":%.9f,\"thread\":%lu,\"inclusive\":true,\"classification\":\"host_part_of_gpu_api\"}\n",name,started,started+duration,duration,thread_id);
 fflush(phase_file);ReleaseSRWLockExclusive(&output_lock);
}
