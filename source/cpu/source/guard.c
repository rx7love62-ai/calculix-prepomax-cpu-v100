#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#include <limits.h>
#include <psapi.h>
#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "io_probe.h"
#include "amg_trial.h"

#pragma comment(lib, "Version.lib")
#pragma comment(lib, "Bcrypt.lib")

#define KIB UINT64_C(1024)
#define MKL_DOMAIN_PARDISO 4
#define MIB (KIB * KIB)
#define MAX_CSR_NNZ INT64_C(500000000)
#define BACKWARD_LIMIT 1.0e-9
#define ICCG_RELATIVE_LIMIT 2.0e-12
#define AUTO_LOW_CAPACITY_MIB UINT64_C(8192)
#define ICCG_PRIORITY_ROWS 100000
#define ICCG_PRIORITY_ENTRIES 2000000
#define FACTOR_CACHE_RESERVE (72 * MIB)

typedef void (__cdecl *Pardiso)(void **, const int *, const int *, const int *,
                                const int *, const int *, const double *, const int *,
                                const int *, int *, const int *, int *, const int *,
                                double *, double *, int *);
typedef int (__cdecl *SetDomainThreads)(int, int);
typedef int (__cdecl *GetDomainMaxThreads)(int);
typedef int (__cdecl *SetInterfaceLayer)(int);
typedef void (__cdecl *SetDynamic)(int);
typedef int (__cdecl *GetDynamic)(void);

typedef enum { INCORE = 0, AUTO = 1, SSD = 2 } Mode;

typedef struct {
    void **handle;
    const int *maxfct, *mnum, *mtype, *n;
    const double *values;
    const int *rows, *columns;
    int *permutation;
    const int *nrhs;
    int *iparm;
    const int *message_level;
    double *b, *x;
    int *error;
} Call;

typedef struct {
    void **handle;
    const double *values;
    const int *rows, *columns;
    int n, mtype, base;
    Mode mode;
    double matrix_norm;
    double *work;
    uint64_t sequence;
    unsigned int solves;
    int dynamic_before_ssd;
    bool hybrid_pending, hybrid_solved;
    unsigned char digest[3][32];
    bool digested;
} Matrix;

typedef struct {
    int n, nnz, nrhs, threads, max_threads, dynamic;
    int controls[64];
    unsigned char digest[2][32];
    int symbolic_kib;
} SsdHint;

static const wchar_t *const MODE_NAMES[] = {L"incore", L"auto", L"ssd"};
static SRWLOCK mutex = SRWLOCK_INIT;
static Pardiso provider;
static SetDomainThreads set_domain_threads;
static GetDomainMaxThreads get_domain_max_threads;
static bool fast_enabled = true;
static bool fast_runtime;
static SsdHint ssd_hint;
static SetDynamic set_dynamic;
static GetDynamic get_dynamic;
static Mode requested_mode;
static int requested_order = -1;
static int effective_threads, active_domain;
static uint64_t requested_mb, budget_mb, commit_limit_mb, next_sequence;
static wchar_t scratch[MAX_PATH], factor_prefix[MAX_PATH];
static Matrix matrix;
typedef enum { POLICY_OFF, POLICY_STRICT, POLICY_BALANCED, POLICY_DEFAULT } Policy;
static Policy read_policy = POLICY_DEFAULT;
static bool cache_attempted, cache_active, grid_requested;
static int certified_first_order_equations;
static wchar_t provider_path[MAX_PATH];

static void record(const char *format, ...)
{
    va_list args;
    fputs("CPU_PARDISO ", stdout);
    va_start(args, format);
    vfprintf(stdout, format, args);
    va_end(args);
    fputc('\n', stdout);
    fflush(stdout);
}

__declspec(noreturn) static void fail(int phase, const char *format, ...)
{
    va_list args;
    fprintf(stderr, "CPU_PARDISO FAIL phase=%d factor=%llu ", phase, matrix.sequence);
    va_start(args, format);
    vfprintf(stderr, format, args);
    va_end(args);
    fputc('\n', stderr);
    fflush(stderr);
    fflush(stdout);
    ExitProcess(90);
}

static uint64_t smaller(uint64_t a, uint64_t b)
{
    return a < b ? a : b;
}

static uint64_t larger(uint64_t a, uint64_t b)
{
    return a > b ? a : b;
}

static double max_double(double a, double b)
{
    return a > b ? a : b;
}

static bool read_env(const wchar_t *name, wchar_t *buffer, DWORD size)
{
    SetLastError(ERROR_SUCCESS);
    const DWORD count = GetEnvironmentVariableW(name, buffer, size);
    if (!count && GetLastError() == ERROR_ENVVAR_NOT_FOUND) {
        buffer[0] = L'\0';
        return false;
    }
    if (!count || count >= size) {
        fail(0, "missing value or value too long for %ls", name);
    }
    return true;
}

static void put_env(const wchar_t *name, const wchar_t *value)
{
    if (!SetEnvironmentVariableW(name, value)) {
        fail(0, "cannot set child environment %ls windows_error=%lu", name, GetLastError());
    }
}

static uint64_t read_mib(const wchar_t *name)
{
    wchar_t value[32];
    if (!read_env(name, value, 32)) {
        return 0;
    }
    uint64_t mib = 0;
    for (const wchar_t *digit = value; *digit; ++digit) {
        if (*digit < L'0' || *digit > L'9' || mib > INT_MAX / 10) {
            fail(0, "%ls must be a positive integer in MiB", name);
        }
        mib = 10 * mib + (uint64_t)(*digit - L'0');
    }
    if (!mib || mib > INT_MAX) {
        fail(0, "%ls must be a positive integer in MiB", name);
    }
    return mib;
}

static uint64_t available_bytes(int phase)
{
    MEMORYSTATUSEX state = {0};
    state.dwLength = sizeof(state);
    if (!GlobalMemoryStatusEx(&state)) {
        fail(phase, "cannot read available physical RAM and commit windows_error=%lu", GetLastError());
    }
    // ullAvailPageFile is the amount this process can still commit, subject to system limits.
    const uint64_t free_bytes = smaller(state.ullAvailPhys, state.ullAvailPageFile);
    const uint64_t reserve = smaller(4096 * MIB, larger(256 * MIB, state.ullTotalPhys / 20));
    uint64_t available = free_bytes > reserve ? free_bytes - reserve : 0;
    if (commit_limit_mb) {
        PROCESS_MEMORY_COUNTERS_EX counters = {0};
        counters.cb = sizeof(counters);
        if (!K32GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS *)&counters, sizeof(counters))) {
            fail(phase, "cannot read process private commit windows_error=%lu", GetLastError());
        }
        const uint64_t limit = commit_limit_mb * MIB;
        const uint64_t in_use = counters.PrivateUsage;
        const uint64_t margin = 8 * MIB;
        const uint64_t remaining = limit > in_use + margin ? limit - in_use - margin : 0;
        record("COMMIT factor=%llu phase=%d limit_mib=%llu private_kib=%llu usable_kib=%llu",
               matrix.sequence, phase, commit_limit_mb, in_use / KIB, remaining / KIB);
        available = smaller(available, remaining);
    }
    return available;
}

static void require_absent(const wchar_t *path, const char *kind, int phase)
{
    if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) {
        fail(phase, "%s already exists", kind);
    }
    const DWORD error = GetLastError();
    if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) {
        fail(phase, "cannot check %s windows_error=%lu", kind, error);
    }
}

static bool can_encode_path(const wchar_t *path)
{
    char bytes[MAX_PATH];
    BOOL used_default = FALSE;
    if (GetACP() == CP_UTF8) {
        return WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, path, -1, bytes,
                                   sizeof(bytes), NULL, NULL) != 0;
    }
    return WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, path, -1, bytes,
                               sizeof(bytes), NULL, &used_default) != 0 && !used_default;
}

static void configure_scratch(void)
{
    wchar_t path[MAX_PATH], volume[MAX_PATH], alias[MAX_PATH], probe[MAX_PATH];
    if (!read_env(L"CCX_CPU_SCRATCH", path, MAX_PATH) ||
        wcslen(path) < 4 || path[1] != L':' || (path[2] != L'\\' && path[2] != L'/')) {
        fail(0, "CCX_CPU_SCRATCH must be an absolute private local directory");
    }
    const DWORD length = GetFullPathNameW(path, MAX_PATH, scratch, NULL);
    if (!length || length > MAX_PATH - 55) {
        fail(0, "scratch path is too long for oneMKL; choose a shorter directory");
    }
    const DWORD attributes = GetFileAttributesW(scratch);
    if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY) ||
        (attributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
        !GetVolumePathNameW(scratch, volume, MAX_PATH) || GetDriveTypeW(volume) != DRIVE_FIXED) {
        fail(0, "scratch must be an existing ordinary directory on a local fixed drive");
    }
    if (!can_encode_path(scratch)) {
        const DWORD alias_length = GetShortPathNameW(scratch, alias, MAX_PATH);
        if (!alias_length || alias_length > MAX_PATH - 55 || !can_encode_path(alias)) {
            fail(0, "oneMKL cannot represent the scratch path in Windows code page %u; choose a shorter ASCII path",
                 GetACP());
        }
        wcscpy_s(scratch, MAX_PATH, alias);
    }
    require_absent(L"pardiso_ooc.cfg", "conflicting pardiso_ooc.cfg in solver working directory", 0);
    swprintf_s(factor_prefix, MAX_PATH, L"%ls\\ccx-pardiso-%lu", scratch, GetCurrentProcessId());
    swprintf_s(probe, MAX_PATH, L"%ls.probe", factor_prefix);
    const HANDLE file = CreateFileW(probe, GENERIC_WRITE, 0, NULL, CREATE_NEW,
                                    FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        fail(0, "cannot create a private SSD test file windows_error=%lu", GetLastError());
    }
    unsigned char marker = 0;
    DWORD written = 0;
    if (!WriteFile(file, &marker, 1, &written, NULL) || written != 1) {
        const DWORD error = GetLastError();
        CloseHandle(file);
        fail(0, "cannot write to private SSD directory windows_error=%lu", error);
    }
    CloseHandle(file);
    wchar_t config_name[64];
    swprintf_s(config_name, 64, L"ccx-pardiso-%lu-disabled.cfg", GetCurrentProcessId());
    swprintf_s(probe, MAX_PATH, L"%ls\\%ls", scratch, config_name);
    require_absent(probe, "unexpected configuration file in scratch", 0);
    put_env(L"MKL_PARDISO_OOC_CFG_PATH", scratch);
    put_env(L"MKL_PARDISO_OOC_CFG_FILE_NAME", config_name);
    put_env(L"MKL_PARDISO_OOC_PATH", scratch);
    put_env(L"MKL_PARDISO_OOC_FILE_NAME", factor_prefix);
    put_env(L"MKL_PARDISO_OOC_MAX_SWAP_SIZE", L"0");
    put_env(L"MKL_PARDISO_OOC_KEEP_FILE", L"1");
}

static void configure(void)
{
    wchar_t value[32];
    if (read_env(L"CCX_CPU_PARDISO_MODE", value, 32)) {
        if (wcscmp(value, L"auto") == 0) {
            requested_mode = AUTO;
        } else if (wcscmp(value, L"ssd") == 0) {
            requested_mode = SSD;
        } else if (wcscmp(value, L"incore") != 0) {
            fail(0, "CCX_CPU_PARDISO_MODE must be incore, auto, or ssd");
        }
    }

    requested_mb = read_mib(L"CCX_CPU_PARDISO_MB");
    commit_limit_mb = read_mib(L"CCX_CPU_COMMIT_MIB");
    if (read_env(L"CCX_CPU_PARDISO_ORDER", value, 32)) {
        if (wcslen(value) != 1 || (value[0] != L'0' && value[0] != L'2' && value[0] != L'3')) {
            fail(0, "CCX_CPU_PARDISO_ORDER must be 0, 2, or 3");
        }
        requested_order = value[0] - L'0';
    }

    if (requested_mode == AUTO && read_env(L"CCX_CPU_PARDISO_SSD_FAST", value, 32)) {
        if (wcscmp(value, L"off") == 0) {
            fast_enabled = false;
        } else if (wcscmp(value, L"predict") != 0) {
            fail(0, "CCX_CPU_PARDISO_SSD_FAST must be predict or off");
        }
    }

    if (requested_mode != INCORE && read_env(L"CCX_CPU_SSD_MIN_READ", value, 32)) {
        if (wcscmp(value, L"off") == 0) read_policy = POLICY_OFF;
        else if (wcscmp(value, L"strict") == 0) read_policy = POLICY_STRICT;
        else if (wcscmp(value, L"balanced") == 0) read_policy = POLICY_BALANCED;
        else fail(0, "CCX_CPU_SSD_MIN_READ must be strict, balanced, or off");
    }

#ifdef CPU_GRID_ENABLED
    wchar_t mapping[96];
    if (requested_mode != INCORE && read_policy != POLICY_OFF &&
        read_env(L"CCX_CPU_GRID_MAP", mapping, ARRAYSIZE(mapping))) {
        grid_requested = wcsncmp(mapping, L"Local\\CCXFD_", 12) == 0;
    }
#endif

    if (requested_mode == AUTO && read_policy == POLICY_DEFAULT &&
        read_env(L"CCX_CPU_FIRST_ORDER_EQUATIONS", value, ARRAYSIZE(value))) {
        wchar_t *end;
        const unsigned long count = wcstoul(value, &end, 10);
        if (value != end && !*end && count >= ICCG_PRIORITY_ROWS && count < INT_MAX) {
            certified_first_order_equations = (int)count;
        }
    }

    const uint64_t usable_mb = available_bytes(0) / MIB;
    budget_mb = requested_mb ? smaller(usable_mb, requested_mb) : usable_mb;
    budget_mb = smaller(budget_mb, INT_MAX);
    if (!budget_mb) {
        fail(0, "no usable physical RAM or private commit after safety reserve");
    }
    // Set the ABI before loading oneMKL and select it explicitly below as well.
    put_env(L"MKL_INTERFACE_LAYER", L"LP64");
    if (requested_mode != INCORE) {
        configure_scratch();
        swprintf_s(value, 32, L"%llu", budget_mb);
        put_env(L"MKL_PARDISO_OOC_MAX_CORE_SIZE", value);
    }
    record("CONFIG mode=%ls requested_mib=%llu effective_mib=%llu available_mib=%llu order_override=%d",
           MODE_NAMES[requested_mode], requested_mb, budget_mb, usable_mb, requested_order);
}

static bool is_tested_intel_runtime(const wchar_t *path)
{
    wchar_t layer[32];
    const DWORD layer_length = GetEnvironmentVariableW(L"MKL_THREADING_LAYER", layer, 32);
    if (layer_length && (layer_length >= 32 || _wcsicmp(layer, L"INTEL") != 0)) {
        return false;
    }

    const DWORD size = GetFileVersionInfoSizeW(path, NULL);
    void *const data = size ? malloc(size) : NULL;
    VS_FIXEDFILEINFO *version = NULL;
    UINT version_size = 0;
    const bool match = data && GetFileVersionInfoW(path, 0, size, data) &&
        VerQueryValueW(data, L"\\", (void **)&version, &version_size) &&
        version_size >= sizeof(*version) && version->dwSignature == VS_FFI_SIGNATURE &&
        version->dwFileVersionMS == MAKELONG(2, 2022) &&
        version->dwFileVersionLS == MAKELONG(0, 1);
    free(data);
    return match;
}

static void load_provider(void)
{
    if (provider) {
        return;
    }
    configure();
    wchar_t path[MAX_PATH];
    HMODULE owner;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (const wchar_t *)&mutex, &owner)) {
        fail(0, "cannot identify the PARDISO guard module");
    }
    const DWORD length = GetModuleFileNameW(owner, path, MAX_PATH);
    if (!length || length >= MAX_PATH) {
        fail(0, "cannot determine the PARDISO guard directory");
    }
    wchar_t *const slash = wcsrchr(path, L'\\');
    if (!slash || wcscpy_s(slash + 1, MAX_PATH - (size_t)(slash + 1 - path), L"mkl_rt.2.dll")) {
        fail(0, "cannot resolve sibling mkl_rt.2.dll");
    }
    if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES && GetLastError() == ERROR_FILE_NOT_FOUND) {
        if (wcscpy_s(slash + 1, MAX_PATH - (size_t)(slash + 1 - path), L"..\\Solver\\mkl_rt.2.dll")) {
            fail(0, "cannot resolve adjacent Solver directory mkl_rt.2.dll");
        }
    }
    // Resolve .. before loading, so the provider gets its actual directory as a search location.
    wchar_t full_path[MAX_PATH];
    const DWORD full_length = GetFullPathNameW(path, MAX_PATH, full_path, NULL);
    if (!full_length || full_length >= MAX_PATH) {
        fail(0, "cannot resolve the absolute oneMKL library path");
    }
    const HMODULE library = LoadLibraryExW(full_path, NULL, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!library) {
        fail(0, "cannot load sibling mkl_rt.2.dll windows_error=%lu", GetLastError());
    }
    if (wcscpy_s(provider_path, ARRAYSIZE(provider_path), full_path)) {
        fail(0, "cannot retain the absolute oneMKL path");
    }
    provider = (Pardiso)GetProcAddress(library, "pardiso_");
    set_domain_threads = (SetDomainThreads)GetProcAddress(library, "MKL_Domain_Set_Num_Threads");
    const SetInterfaceLayer set_interface = (SetInterfaceLayer)GetProcAddress(library, "MKL_Set_Interface_Layer");
    set_dynamic = (SetDynamic)GetProcAddress(library, "MKL_Set_Dynamic");
    get_dynamic = (GetDynamic)GetProcAddress(library, "MKL_Get_Dynamic");
    if (!provider || !set_domain_threads || !set_interface || !set_dynamic || !get_dynamic) {
        fail(0, "missing required entry points in sibling mkl_rt.2.dll");
    }
    if (set_interface(0) != 0) {
        fail(0, "oneMKL did not select the 32-bit integer LP64 interface");
    }
    if (requested_mode == AUTO && fast_enabled) {
        get_domain_max_threads = (GetDomainMaxThreads)GetProcAddress(library, "MKL_Domain_Get_Max_Threads");
        fast_runtime = get_domain_max_threads && is_tested_intel_runtime(full_path);
    }
    if (requested_mode == SSD) {
        set_dynamic(0);
    }
}

__declspec(dllexport) int __cdecl MKL_Domain_Set_Num_Threads(int nth, int domain)
{
    AcquireSRWLockExclusive(&mutex);
    load_provider();
    if (matrix.handle && (nth != effective_threads || domain != active_domain)) {
        fail(0, "PARDISO thread request changed while a factorization is active");
    }
    const int result = set_domain_threads(nth, domain);
    if (!result) {
        fail(0, "MKL_Domain_Set_Num_Threads rejected threads=%d domain=%d", nth, domain);
    }
    effective_threads = nth;
    active_domain = domain;
    ReleaseSRWLockExclusive(&mutex);
    return result;
}

static const char *provider_message(int error)
{
    switch (error) {
        case -1: return "inconsistent arguments";
        case -2: return "memory allocation failed";
        case -3: return "ordering problem";
        case -4: return "numerical factorization or refinement failed";
        case -5: return "internal oneMKL failure";
        case -6: return "preordering failed";
        case -7: return "diagonal matrix problem";
        case -8: return "32-bit integer overflow";
        case -9: return "insufficient memory for out-of-core operation";
        case -10: return "could not open out-of-core factor files";
        case -11: return "out-of-core file read or write failed";
        default: return "other oneMKL error";
    }
}

static ULONGLONG invoke_phase(const Call *c, int phase)
{
    const bool check_cache = cache_active && c->iparm[59] == SSD;
    if (check_cache) probe_begin(matrix.sequence, phase);
    *c->error = INT_MAX;
    const ULONGLONG start = GetTickCount64();
    provider(c->handle, c->maxfct, c->mnum, c->mtype, &phase, c->n, c->values,
             c->rows, c->columns, c->permutation, c->nrhs, c->iparm,
             c->message_level, c->b, c->x, c->error);
    const ULONGLONG elapsed=GetTickCount64()-start;
    if (check_cache && !probe_finish(*c->error)) {
        fail(phase, "private SSD cache integrity check failed");
    }
    return elapsed;
}

static void report_phase(const Call *c, int phase, ULONGLONG elapsed)
{
    if (*c->error != 0) {
        fail(phase, "oneMKL error=%d reason=%s mode=%ls effective_mib=%llu elapsed_ms=%llu",
             *c->error, provider_message(*c->error), MODE_NAMES[requested_mode], budget_mb, elapsed);
    }
    record("PHASE factor=%llu phase=%d error=0 iparm59=%d elapsed_ms=%llu",
           matrix.sequence, phase, c->iparm[59], elapsed);
}

static void run_phase(const Call *c, int phase)
{
    report_phase(c, phase, invoke_phase(c, phase));
}

static bool symmetric(void)
{
    return matrix.mtype == -2 || matrix.mtype == 2;
}

static void repeat_drop(void);
static double *work_vector(size_t n)
{
    if ((uint64_t)n * sizeof(double) >= available_bytes(11)) {
        fail(11, "insufficient physical RAM or commit for an FP64 residual workspace of %zu rows", n);
    }
    double *work = calloc(n, sizeof(double));
    if (!work) {
        repeat_drop();
        work = calloc(n, sizeof(double));
    }
    if (!work) {
        fail(11, "cannot allocate a residual workspace for %zu rows", n);
    }
    return work;
}

static void check_call_shape(const Call *c)
{
    const int *const p = c->iparm;
    if (*c->maxfct != 1 || *c->mnum != 1 || p[0] != 1 || p[3] ||
        p[4] || p[5] || p[11] || p[27] || p[30] || p[35] || p[36] || p[38] || p[42] ||
        (p[34] != 0 && p[34] != 1)) {
        fail(11, "unsupported PARDISO configuration (requires direct real FP64 CSR with a separate solution vector)");
    }
    if (*c->mtype != -2 && *c->mtype != 2 && *c->mtype != 1 && *c->mtype != 11) {
        fail(11, "unsupported real matrix type mtype=%d", *c->mtype);
    }
    if (!c->values || !c->rows || !c->columns || *c->n <= 0 || *c->n >= INT_MAX || *c->nrhs <= 0) {
        fail(11, "invalid CSR or right-hand-side dimensions n=%d nrhs=%d", *c->n, *c->nrhs);
    }
}

static bool known_structure(const Call *c,int nnz,bool *same_values);
static void read_matrix(const Call *c)
{
    const int n = matrix.n;
    const int base = matrix.base;
    const int64_t nnz = (int64_t)c->rows[n] - base;
    if (c->rows[0] != base || nnz <= 0 || nnz >= MAX_CSR_NNZ) {
        fail(11, "invalid or excessive LP64 CSR entries nnz=%lld limit=%lld n=%d base=%d row0=%d rowN=%d p0=%d mtype=%d",
             nnz, MAX_CSR_NNZ - 1, n, base, c->rows[0], c->rows[n], c->iparm[0], matrix.mtype);
    }

    const bool upper = symmetric();
    if (upper) {
        matrix.work = work_vector((size_t)n);
    }
    bool same_values=false;
    const bool checked=known_structure(c,(int)nnz,&same_values);
    // The saved norm is bound to every FP64 byte and the complete CSR.
    if(same_values)record("REPEAT_NORM factor=%llu reused=1",matrix.sequence);
    for (int row = 0; !same_values && row < n; ++row) {
        const int begin = c->rows[row];
        const int end = c->rows[row + 1];
        if (begin < base || end < begin || end > c->rows[n]) {
            fail(11, "invalid CSR row offsets at row=%d", row + base);
        }
        int previous = base - 1;
        double sum = 0.0;
        for (int j = begin - base; j < end - base; ++j) {
            const int col = c->columns[j];
            const double magnitude = fabs(c->values[j]);
            if ((!checked && (col <= previous || col - base >= n || (upper && col < row + base))) || !isfinite(magnitude)) {
                fail(11, "invalid column or nonfinite CSR coefficient at row=%d column=%d", row + base, col);
            }
            previous = col;
            sum += magnitude;
            if (upper && col != row + base) {
                matrix.work[col - base] += magnitude;
            }
        }
        if (upper) {
            sum += matrix.work[row];
        }
        if (!isfinite(sum)) {
            fail(11, "CSR infinity norm overflow at row=%d", row + base);
        }
        matrix.matrix_norm = max_double(matrix.matrix_norm, sum);
    }

    record("MATRIX factor=%llu n=%d nnz=%lld mtype=%d threads=%d order=%d scaling=%d matching=%d pivot=%d symmetry_pivot=%d norm_a=%.17g",
           matrix.sequence, n, nnz, matrix.mtype, effective_threads, c->iparm[1],
           c->iparm[10], c->iparm[12], c->iparm[9], c->iparm[20], matrix.matrix_norm);
}

static void check_disk_space(uint64_t required, int phase)
{
    ULARGE_INTEGER free_bytes;
    if (!GetDiskFreeSpaceExW(scratch, &free_bytes, NULL, NULL)) {
        fail(phase, "could not query SSD free space windows_error=%lu", GetLastError());
    }
    record("DISK factor=%llu free_bytes=%llu estimated_required_bytes=%llu",
           matrix.sequence, free_bytes.QuadPart, required);
    if (free_bytes.QuadPart < required) {
        fail(phase, "insufficient free SSD space free_bytes=%llu estimated_required_bytes=%llu",
             free_bytes.QuadPart, required);
    }
}

static unsigned count_factor_files(int phase, uint64_t *total_bytes)
{
    if (total_bytes) {
        *total_bytes = 0;
    }
    wchar_t pattern[MAX_PATH];
    swprintf_s(pattern, MAX_PATH, L"%ls*", factor_prefix);
    WIN32_FIND_DATAW data;
    HANDLE file = FindFirstFileW(pattern, &data);
    if (file == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        if (error != ERROR_FILE_NOT_FOUND) {
            fail(phase, "cannot inspect private SSD factor files windows_error=%lu", error);
        }
        return 0;
    }
    unsigned count = 0;
    do {
        if (!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
            ++count;
            if (total_bytes) {
                const uint64_t size = ((uint64_t)data.nFileSizeHigh << 32) | data.nFileSizeLow;
                if (size > UINT64_MAX - *total_bytes) {
                    fail(phase, "SSD factor file sizes overflow");
                }
                *total_bytes += size;
            }
        }
    } while (FindNextFileW(file, &data));
    const DWORD end = GetLastError();
    FindClose(file);
    if (end != ERROR_NO_MORE_FILES) {
        fail(phase, "cannot read private SSD file list windows_error=%lu", end);
    }
    return count;
}

static bool choose_factor_mode(const Call *c, bool ssd_symbolic, bool predicted)
{
    const int *const p = c->iparm;
    const int symbolic = p[14];
    const int permanent = p[15];
    const int factors = p[16];
    const int factor_nnz = p[17];
    const int ooc_extra = p[62];
    if (symbolic < 0 || permanent < 0 || factors < 0 || factor_nnz <= 0 || ooc_extra < 0 ||
        (matrix.n >= 1024 && (!symbolic || !permanent || !factors))) {
        if (predicted) {
            return false;
        }
        fail(11, "missing or invalid oneMKL capacity estimates symbolic_kib=%d permanent_kib=%d factors_kib=%d factor_nnz=%d ooc_extra_kib=%d",
             symbolic, permanent, factors, factor_nnz, ooc_extra);
    }
    const uint64_t peak_incore = larger((uint64_t)symbolic, (uint64_t)permanent + factors);
    const uint64_t known_ooc_kib = larger((uint64_t)symbolic, (uint64_t)permanent + ooc_extra);
    const char *const ooc_estimate = ooc_extra > 0 ? "reported" : "provider_check";
    const uint64_t limit_kib = budget_mb * KIB;
    if (predicted && (peak_incore < limit_kib || known_ooc_kib >= limit_kib)) {
        return false;
    }
    const bool to_disk = ssd_symbolic || (requested_mode == AUTO && peak_incore >= limit_kib);
    const uint64_t peak_kib = to_disk ? known_ooc_kib : peak_incore;
    // This shipped oneMKL build can leave [62] at zero for large sparse systems.
    // Count no unknown estimate as zero required work: check the known lower bound,
    // reserve the entire remaining configured cap, then require phase 22 to succeed
    // under oneMKL's own stricter limit (including its -9 check).
    const uint64_t incremental_kib = to_disk
        ? limit_kib - smaller(limit_kib, (uint64_t)permanent) : (uint64_t)factors;
    const uint64_t available_kib = peak_kib >= limit_kib ? 0 : available_bytes(11) / KIB;
    if (predicted && incremental_kib >= available_kib) {
        return false;
    }
    matrix.mode = to_disk ? SSD : INCORE;
    record("CAPACITY factor=%llu symbolic_kib=%d permanent_kib=%d factors_kib=%d ooc_extra_kib_raw=%d ooc_estimate=%s peak_incore_kib=%llu known_ooc_minimum_kib=%llu factor_nnz=%d effective_mode=%ls",
           matrix.sequence, symbolic, permanent, factors, ooc_extra, ooc_estimate, peak_incore,
           known_ooc_kib, factor_nnz, MODE_NAMES[matrix.mode]);
    if (peak_kib >= limit_kib) {
        fail(11, "symbolic estimates exceed the PARDISO RAM budget required_kib=%llu budget_kib=%llu",
             peak_kib, limit_kib);
    }
    if (incremental_kib >= available_kib) {
        fail(11, "remaining physical RAM or commit is insufficient before factorization extra_kib=%llu available_kib=%llu",
             incremental_kib, available_kib);
    }
    return true;
}

static void check_ssd_destination(const Call *c)
{
    // Admission estimate. Every provider I/O result is checked separately.
    const int *const p = c->iparm;
    const uint64_t factor_estimate = larger((uint64_t)p[16] * KIB, (uint64_t)p[17] * 8);
    check_disk_space(2 * factor_estimate + 64 * MIB, 11);
    if (count_factor_files(11, NULL)) {
        fail(11, "unexpected SSD factor files existed before factorization");
    }
}

static bool fast_shape(const int controls[64])
{
    return fast_runtime && requested_mode == AUTO && matrix.mtype == -2 &&
        controls[10] == 0 && controls[12] == 0 && controls[33] == 0 &&
        active_domain == MKL_DOMAIN_PARDISO && effective_threads >= 2;
}

static bool digest_structure(const Call *c, SsdHint *hint)
{
    const uint64_t row_bytes = ((uint64_t)matrix.n + 1) * sizeof(int);
    if (row_bytes > ULONG_MAX) {
        return false;
    }
    const ULONGLONG start = GetTickCount64();
    const ULONG column_bytes = (ULONG)hint->nnz * sizeof(int);
    const bool valid = BCryptHash(BCRYPT_SHA256_ALG_HANDLE, NULL, 0,
                                  (unsigned char *)c->rows, (ULONG)row_bytes,
                                  hint->digest[0], sizeof(hint->digest[0])) >= 0 &&
        BCryptHash(BCRYPT_SHA256_ALG_HANDLE, NULL, 0, (unsigned char *)c->columns,
                   column_bytes, hint->digest[1], sizeof(hint->digest[1])) >= 0;
    record("SSD_FAST_HASH factor=%llu bytes=%llu elapsed_ms=%llu valid=%d",
           matrix.sequence, row_bytes + column_bytes, GetTickCount64() - start, valid);
    return valid;
}

static bool matching_hint(const Call *c, SsdHint *hint, bool *digested)
{
    if (hint->n != ssd_hint.n || hint->nnz != ssd_hint.nnz || hint->nrhs != ssd_hint.nrhs ||
        hint->threads != ssd_hint.threads || hint->max_threads != ssd_hint.max_threads ||
        hint->dynamic != ssd_hint.dynamic ||
        memcmp(hint->controls, ssd_hint.controls, sizeof(hint->controls))) {
        return false;
    }
    *digested = digest_structure(c, hint);
    return *digested && memcmp(hint->digest, ssd_hint.digest, sizeof(hint->digest)) == 0 &&
        (uint64_t)ssd_hint.symbolic_kib < available_bytes(11) / KIB;
}

static void release_for_analysis(const Call *c, const int original_controls[64], Mode release_mode)
{
    c->iparm[59] = release_mode;
    run_phase(c, -1);
    if (release_mode == SSD && count_factor_files(-1, NULL)) {
        fail(-1, "oneMKL left partial SSD factors after releasing the transition");
    }
    memcpy(c->iparm, original_controls, 64 * sizeof(int));
}

static void enable_ssd_cache(void)
{
    if (cache_attempted || read_policy == POLICY_OFF) return;
    cache_attempted = true;

    // Do not take the optional cache out of memory already budgeted for PARDISO.
    const uint64_t available = available_bytes(11);
    if (available <= budget_mb * MIB + FACTOR_CACHE_RESERVE) {
        record("SSD_CACHE enabled=0 reason=capacity allowance_bytes=%llu", available);
        return;
    }
    if (!is_tested_intel_runtime(provider_path)) {
        record("SSD_CACHE enabled=0 reason=provider");
        return;
    }
    cache_active = probe_start_mkl(provider_path, factor_prefix);
    record("SSD_CACHE enabled=%d cache_mib=%d", cache_active, cache_active ? 64 : 0);
}

static void reanalyze_ssd(const Call *c, const int original_controls[64])
{
    record("REANALYZE factor=%llu from=incore to=ssd", matrix.sequence);
    release_for_analysis(c, original_controls, INCORE);
    enable_ssd_cache();
    set_dynamic(0);
    c->iparm[59] = SSD;
    run_phase(c, 11);
    choose_factor_mode(c, true, false);
}

static bool recoverable_mode_error(int error)
{
    return error == -1 || error == -9;
}

static bool try_predicted_numeric(const Call *c)
{
    check_ssd_destination(c);
    c->iparm[59] = SSD;
    const ULONGLONG elapsed = invoke_phase(c, 22);
    const int error = *c->error;
    uint64_t bytes = 0;
    const unsigned count = error == 0 ? count_factor_files(22, &bytes) : 0;
    if (recoverable_mode_error(error) || (error == 0 && !count)) {
        record("SSD_FAST_FALLBACK factor=%llu strategy=predict phase=22 error=%d files=%u elapsed_ms=%llu",
               matrix.sequence, error, count, elapsed);
        return false;
    }

    report_phase(c, 22, elapsed);
    record("FACTORS factor=%llu files=%u bytes=%llu mode=ssd", matrix.sequence, count, bytes);
    return true;
}

static bool try_predicted_factor(const Call *c, const int original_controls[64], int initial_dynamic)
{
    matrix.dynamic_before_ssd = initial_dynamic;
    enable_ssd_cache();
    set_dynamic(0);
    c->iparm[59] = SSD;
    record("SSD_FAST factor=%llu strategy=predict", matrix.sequence);
    const ULONGLONG elapsed = invoke_phase(c, 11);
    const int error = *c->error;
    if (!recoverable_mode_error(error)) {
        report_phase(c, 11, elapsed);
        if (choose_factor_mode(c, true, true)) {
            if (try_predicted_numeric(c)) {
                return true;
            }
        } else {
            record("SSD_FAST_FALLBACK factor=%llu strategy=predict phase=11 reason=capacity", matrix.sequence);
        }
    } else {
        record("SSD_FAST_FALLBACK factor=%llu strategy=predict phase=11 error=%d elapsed_ms=%llu",
               matrix.sequence, error, elapsed);
    }

    release_for_analysis(c, original_controls, SSD);
    set_dynamic(matrix.dynamic_before_ssd);
    return false;
}

static void start_provider_factor(const Call *c)
{
    const int original_report = c->iparm[17];
    c->iparm[17] = -1;
    c->iparm[59] = requested_mode == SSD ? SSD : INCORE;
    if (requested_mode == SSD) enable_ssd_cache();
    int original_controls[64] = {0};
    if (requested_mode == AUTO) {
        memcpy(original_controls, c->iparm, sizeof(original_controls));
    }
    SsdHint hint = {0};
    if (fast_shape(original_controls) && (c->iparm[1] == 0 || c->iparm[1] == 2)) {
        hint.max_threads = get_domain_max_threads(MKL_DOMAIN_PARDISO);
    }
    const bool predict = hint.max_threads >= 2;
    bool digested = false, factored = false;
    if (predict) {
        hint.n = matrix.n;
        hint.nnz = c->rows[matrix.n] - matrix.base;
        hint.nrhs = *c->nrhs;
        hint.threads = effective_threads;
        hint.dynamic = get_dynamic();
        memcpy(hint.controls, original_controls, sizeof(hint.controls));
        if (matching_hint(c, &hint, &digested)) {
            factored = try_predicted_factor(c, original_controls, hint.dynamic);
        }
    }
    ssd_hint.n = 0;
    if (!factored) {
        run_phase(c, 11);
        choose_factor_mode(c, requested_mode == SSD, false);
        if (requested_mode == AUTO && matrix.mode == SSD) {
            matrix.dynamic_before_ssd = get_dynamic();
            reanalyze_ssd(c, original_controls);
        }
    }
    const int symbolic_kib = c->iparm[14];
    if (!factored) {
        if (matrix.mode == SSD) {
            check_ssd_destination(c);
        }
        c->iparm[59] = matrix.mode;
        run_phase(c, 22);
        if (matrix.mode == SSD) {
            uint64_t bytes;
            const unsigned count = count_factor_files(22, &bytes);
            if (!count) {
                fail(22, "oneMKL returned success without creating factors in the private SSD directory");
            }
            record("FACTORS factor=%llu files=%u bytes=%llu mode=ssd", matrix.sequence, count, bytes);
        }
    }
    if (predict && matrix.mode == SSD && hint.max_threads == get_domain_max_threads(MKL_DOMAIN_PARDISO) &&
        (digested || digest_structure(c, &hint))) {
        hint.symbolic_kib = symbolic_kib;
        ssd_hint = hint;
    }
    if (original_report >= 0) {
        c->iparm[17] = original_report;
    }
}

#include "reuse.inc"
// Set by the native launcher only after classifying an eligible static job.
static bool wall_active;
static int wall_method;
static bool wall_attempt(const Call *c)
{
    wchar_t value[24];
    if (matrix.mtype!=-2 || *c->nrhs!=1 || requested_mode!=AUTO || requested_mb ||
        commit_limit_mb || grid_requested || read_policy!=POLICY_DEFAULT || !fast_runtime ||
        !read_env(L"CCX_CPU_WALL_ELASTIC",value,24) || wcscmp(value,L"1")!=0 ||
        budget_mb<=AUTO_LOW_CAPACITY_MIB || matrix.n<30000) return false;
    wall_method=2;
    if(read_env(L"CCX_CPU_WALL",value,24)){
        if(wcscmp(value,L"off")==0)return false;
        if(wcscmp(value,L"ldlt")==0)wall_method=-2;
        else if(wcscmp(value,L"auto")!=0 && wcscmp(value,L"chol")!=0)return false;
    }
    return true;
}
#include "mixed.inc"

static bool iccg_first(const Call *c)
{
    return grid_requested ||
           (matrix.n >= ICCG_PRIORITY_ROWS && c->rows[matrix.n] - matrix.base >= ICCG_PRIORITY_ENTRIES);
}

static bool allow_capacity_hybrid(void)
{
    return read_policy == POLICY_STRICT || read_policy == POLICY_BALANCED ||
           budget_mb <= AUTO_LOW_CAPACITY_MIB;
}

static bool hybrid_enabled(const Call *c)
{
    if (requested_mode == INCORE || read_policy == POLICY_OFF || !symmetric() || *c->nrhs != 1) {
        return false;
    }
    if (read_policy == POLICY_STRICT || read_policy == POLICY_BALANCED) return true;
    const bool first_order = certified_first_order_equations == matrix.n;
    return requested_mode == AUTO && (grid_requested ||
           ((first_order || allow_capacity_hybrid()) && iccg_first(c)));
}

#include "repeated.inc"
#include "precision.inc"

static void start_factor(const Call *c)
{
    if (matrix.handle) {
        fail(11, "new factorization started before previous factors were released");
    }
    matrix.sequence = ++next_sequence;
    check_call_shape(c);
    matrix.handle = c->handle;
    matrix.values = c->values;
    matrix.rows = c->rows;
    matrix.columns = c->columns;
    matrix.n = *c->n;
    matrix.mtype = *c->mtype;
    matrix.base = 1 - c->iparm[34];
    if (requested_order >= 0) {
        c->iparm[1] = requested_order;
    }
    // Make room before allocating a symmetric residual workspace.
    if(repeat_plan.open && (matrix.n!=repeat_plan.n || matrix.mtype!=repeat_plan.mt ||
       (symmetric() && (uint64_t)matrix.n*sizeof(double)>=available_bytes(11))))repeat_drop();
    read_matrix(c);
    wall_active=wall_attempt(c);
    if (repeat_factor(c)) {clear_reuse();return;}
    if (wall_active) {
        clear_reuse();
        if (choose_direct_before_factor(c)) {
            wall_active=false;
            start_provider_factor(c);
            return;
        }
        if (factor_mixed(c,c->iparm[17])) {
            matrix.hybrid_pending=true;
            c->iparm[59]=INCORE; *c->error=0;
            record("WALL_ACTIVE n=%d method=%d",matrix.n,wall_method);
            return;
        }
        wall_active=false;
        record("WALL_FALLBACK stage=factor");
        start_provider_factor(c);return;
    }
    if (hybrid_enabled(c)) {
        matrix.hybrid_pending = true;
        ssd_hint.n = 0;
        c->iparm[59] = INCORE;
        *c->error = 0;
        record("CPU_HYBRID factor=%llu n=%d priority=%s policy=%ls",
               matrix.sequence, matrix.n, iccg_first(c) ? "iccg" : "mixed",
               read_policy == POLICY_BALANCED ? L"balanced" : L"strict");
        return;
    }
    clear_reuse();
    start_provider_factor(c);
}

static void check_same_factor(const Call *c, int phase)
{
    if (!matrix.handle || c->handle != matrix.handle || c->values != matrix.values ||
        c->rows != matrix.rows || c->columns != matrix.columns ||
        *c->n != matrix.n || *c->mtype != matrix.mtype || 1 - c->iparm[34] != matrix.base) {
        fail(phase, "PARDISO matrix or factor handle changed outside symbolic analysis");
    }
}

static double residual(const Call *c, const double *b, const double *x)
{
    const int n = matrix.n;
    const int base = matrix.base;
    const bool upper = symmetric();
    double norm_b = 0.0, norm_x = 0.0, norm_r = 0.0;
    if (upper) {
        memcpy(matrix.work, b, (size_t)n * sizeof(double));
    }
    for (int row = 0; row < n; ++row) {
        if (!isfinite(x[row]) || !isfinite(b[row])) {
            return INFINITY;
        }
        norm_x = max_double(norm_x, fabs(x[row]));
        norm_b = max_double(norm_b, fabs(b[row]));
        const int end = c->rows[row + 1] - base;
        double sum = upper ? matrix.work[row] : b[row];
        for (int j = c->rows[row] - base; j < end; ++j) {
            const int col = c->columns[j] - base;
            const double a = c->values[j];
            sum -= a * x[col];
            if (upper && col != row) {
                matrix.work[col] -= a * x[row];
            }
        }
        if (!isfinite(sum)) {
            return INFINITY;
        }
        if (matrix.work) matrix.work[row] = sum;
        norm_r = max_double(norm_r, fabs(sum));
    }
    const double denominator = matrix.matrix_norm * norm_x + norm_b;
    if (!isfinite(denominator)) {
        return INFINITY;
    }
    if (denominator == 0.0) {
        return norm_x == 0.0 && norm_r == 0.0 ? 0.0 : INFINITY;
    }
    return norm_r / denominator;
}

#ifdef CPU_GRID_ENABLED
#include "cpu_grid_hook.inc"
#endif

static bool solve_amg_candidate(const Call *c, double *verified_backward,
                                bool allow_iccg, bool limit_trial)
{
    static const char *const reason[] = {
        "converged", "ineligible", "capacity", "nonpositive_curvature",
        "iteration_limit", "nonfinite", "iccg_library", "backward_error", "breakdown", "stagnation"
    };
    const ULONGLONG start = GetTickCount64();
    const uint64_t allowance = available_bytes(33);
    const int iterations = limit_trial ? 480 : 1000;
#ifdef CPU_GRID_ENABLED
    if (*c->nrhs == 1 && try_cpu_grid(c, allowance, iterations)) {
        const double backward = residual(c, c->b, c->x);
        if (isfinite(backward) && backward <= BACKWARD_LIMIT) {
            *verified_backward = backward;
            return true;
        }
        record("CPU_GRID_FALLBACK factor=%llu reason=guard_residual", matrix.sequence);
    }
#endif
    if (!allow_iccg) return false;
    const int method = effective_threads;
    QaAmgReport result = {0};
    QaAmgStatus status = QA_AMG_INELIGIBLE;
    double backward = INFINITY;
    if (*c->nrhs == 1) {
        status = qa_amg(c->rows, c->columns, c->values, matrix.n, matrix.base, c->b, c->x,
                        allowance, iterations, 1e-11, method, limit_trial, &result);
        if (status == QA_AMG_OK) {
            double x_max = 0.0, b_max = 0.0;
            for (int i = 0; i < matrix.n; ++i) {
                x_max = max_double(x_max, fabs(c->x[i]));
                b_max = max_double(b_max, fabs(c->b[i]));
            }
            if (isfinite(matrix.matrix_norm * x_max + b_max)) {
                backward = residual(c, c->b, c->x);
            }
            if (!isfinite(backward) || backward > BACKWARD_LIMIT) {
                status = QA_AMG_BACKWARD;
            }
        }
    }
    record("QA_ICCG factor=%llu status=%d reason=%s iterations=%d method=%d scaled_relative=%.17g "
           "backward=%.17g estimate_bytes=%llu allowance_bytes=%llu hierarchy_bytes=%llu elapsed_ms=%llu",
           matrix.sequence, status, reason[status], result.iterations, result.method, result.relative_residual,
           backward, result.predicted_bytes, allowance, result.hierarchy_bytes, GetTickCount64() - start);
    if (status != QA_AMG_OK) return false;
    *verified_backward = backward;
    return true;
}

static void solve(const Call *c)
{
    check_same_factor(c, 33);
    const int64_t entries = (int64_t)*c->nrhs * *c->n;
    if (*c->nrhs <= 0 || entries > INT_MAX || !c->x || !c->b || c->x == c->b ||
        c->iparm[5] || c->iparm[11] || c->iparm[27]) {
        fail(33, "invalid LP64 right-hand sides or solution buffer nrhs=%d n=%d", *c->nrhs, *c->n);
    }
    for (int64_t i = 0; i < entries; ++i) {
        if (!isfinite(c->b[i])) {
            fail(33, "nonfinite right-hand side before solve at index=%lld", i);
        }
    }
    bool candidate = false;
    bool score_ready = false;
    double maximum = 0.0;
    if (repeat_plan.active) {
        if(!repeat_solve(c)) {
            record("REPEAT_FALLBACK stage=solution");
            repeat_drop();
            repeat_plan_blocked=true;
            memset(c->x,0,(size_t)entries*sizeof(double));
            start_provider_factor(c);
        } else {candidate=true;score_ready=true;maximum=repeat_plan.last_back;}
    } else if (wall_active) {
        if (mixed.active) candidate=solve_mixed(c);
        if (candidate) {
            const ULONGLONG check_start=GetTickCount64();
            const double checked=residual(c,c->b,c->x);
            candidate=isfinite(checked) && checked<=1e-15;
            record("WALL_CHECK independent=%.17g ok=%d ms=%llu",checked,candidate,GetTickCount64()-check_start);
            if (candidate) {score_ready=true;maximum=checked;}
        }
        matrix.hybrid_pending=false;matrix.hybrid_solved=candidate;
        if (!candidate) {
            if(mixed.active)clear_mixed(c);
            wall_active=false;
            record("WALL_FALLBACK stage=refine");
            memset(c->x,0,(size_t)entries*sizeof(double));
            start_provider_factor(c);
        }
    } else if (matrix.hybrid_pending || matrix.hybrid_solved) {
        candidate = try_reuse(c, &maximum);
        score_ready = candidate;
        if (!candidate && *c->nrhs == 1) {
            const bool low_capacity = allow_capacity_hybrid();
            const bool first_order_trial = !low_capacity && certified_first_order_equations == matrix.n;
            const bool allow_iccg = low_capacity || first_order_trial;
            const bool pcg_first = iccg_first(c);
            if (pcg_first && !mixed.active) {
                candidate = solve_amg_candidate(c, &maximum, allow_iccg, first_order_trial);
                score_ready = candidate;
            }
            if (!candidate && (mixed.active || (low_capacity && factor_mixed(c, c->iparm[17])))) {
                candidate = solve_mixed(c);
                if (!candidate) {
                    clear_mixed(c);
                    record("MIXED_FALLBACK factor=%llu reason=refinement", matrix.sequence);
                }
            }
            if (!candidate && !pcg_first) {
                candidate = solve_amg_candidate(c, &maximum, allow_iccg, first_order_trial);
                score_ready = candidate;
            }
        }
        matrix.hybrid_pending = false;
        matrix.hybrid_solved = candidate;
        if (!candidate) {
            if (mixed.active) clear_mixed(c);
            record("QA_ICCG_FALLBACK factor=%llu provider=pardiso", matrix.sequence);
            memset(c->x, 0, (size_t)entries * sizeof(double));
            start_provider_factor(c);
        }
    }
    if (candidate) {
        c->iparm[59] = INCORE;
        *c->error = 0;
    } else {
        c->iparm[59] = matrix.mode;
        run_phase(c, 33);
    }
    const ULONGLONG start = GetTickCount64();
    for (int rhs = 0; !score_ready && rhs < *c->nrhs; ++rhs) {
        const size_t offset = (size_t)rhs * (size_t)*c->n;
        const double error = residual(c, c->b + offset, c->x + offset);
        if (!isfinite(error) || error > BACKWARD_LIMIT) {
            fail(33, "FP64 backward error exceeded rhs=%d error=%.17g limit=%.3g", rhs + 1, error, BACKWARD_LIMIT);
        }
        maximum = max_double(maximum, error);
    }
    record("VERIFIED factor=%llu solve=%u n=%d mtype=%d nrhs=%d backward_error=%.17g limit=%.3g verify_ms=%llu",
           matrix.sequence, ++matrix.solves, matrix.n, matrix.mtype, *c->nrhs, maximum,
           BACKWARD_LIMIT, GetTickCount64() - start);
    if (candidate && !wall_active && !repeat_plan.active) remember_solution(c);
}

static void finish_factor(const Call *c)
{
    check_same_factor(c, -1);
    if(repeat_plan.active){
        repeat_release(c);
        free(matrix.work);memset(&matrix,0,sizeof(matrix));*c->error=0;
        return;
    }
    if (mixed.active) {
        clear_mixed(c); *c->error=0; free(matrix.work);
        memset(&matrix,0,sizeof(matrix)); return;
    }
    if (matrix.hybrid_pending || matrix.hybrid_solved) {
        *c->error = 0;
    } else {
        c->iparm[59] = matrix.mode;
        run_phase(c, -1);
    }
    if (matrix.mode == SSD) {
        if (count_factor_files(-1, NULL)) {
            fail(-1, "oneMKL left unexpected factor files after release");
        }
        if (requested_mode == AUTO) {
            set_dynamic(matrix.dynamic_before_ssd);
        }
    }
    if (!matrix.solves) {
        ssd_hint.n = 0;
        clear_reuse();
    }
    free(matrix.work);
    memset(&matrix, 0, sizeof(matrix));
}

__declspec(dllexport) void __cdecl pardiso_(void **handle, const int *maxfct, const int *mnum,
    const int *mtype, const int *phase, const int *n, const double *a, const int *ia, const int *ja,
    int *perm, const int *nrhs, int *iparm, const int *msglvl, double *b, double *x, int *error)
{
    AcquireSRWLockExclusive(&mutex);
    load_provider();
    const Call call = {handle, maxfct, mnum, mtype, n, a, ia, ja, perm, nrhs, iparm, msglvl, b, x, error};
    switch (*phase) {
        case 12: start_factor(&call); break;
        case 33: solve(&call); break;
        case -1: finish_factor(&call); break;
        default: fail(*phase, "unsupported CalculiX PARDISO phase");
    }
    ReleaseSRWLockExclusive(&mutex);
}
