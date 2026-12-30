#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <share.h>
#include "iterative_api.h"

#include <algorithm>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using Pardiso = void (__cdecl*)(void*, const int*, const int*, const int*, const int*, const int*,
    const double*, const int*, const int*, int*, const int*, int*, const int*, double*, double*, int*);
using ThreadFn = int (__cdecl*)(int, int);
using Clock = std::chrono::steady_clock;
constexpr unsigned long long mib = 1ULL << 20;
constexpr unsigned long long gib = 1ULL << 30;

std::wstring option(const wchar_t* key) {
    wchar_t value[128]{};
    const DWORD length = GetEnvironmentVariableW(key, value, 128);
    return length == 0 || length >= 128 ? L"" : std::wstring(value, length);
}
bool flag(const wchar_t* key) { return option(key) == L"1"; }

unsigned long long count_option(const wchar_t* key, unsigned long long fallback,
                                unsigned long long low, unsigned long long high) {
    const auto raw = option(key);
    if (raw.empty() || raw.find_first_not_of(L"0123456789") != std::wstring::npos) return fallback;
    wchar_t* end = nullptr;
    const auto number = std::wcstoull(raw.c_str(), &end, 10);
    return !*end && number >= low && number <= high ? number : fallback;
}

double elapsed(Clock::time_point start) {
    return std::chrono::duration<double>(Clock::now()-start).count();
}

void log(const char* event, int n, int nnz, const IterativeReport& report, const char* reason = nullptr) noexcept {
    // The launcher initializes this per-job path before starting the solver.
    const DWORD length = GetEnvironmentVariableW(L"CCX_GPU_LOG", nullptr, 0);
    FILE* file = nullptr;
    if (length > 1 && length <= 32768) {
        wchar_t path[32768];
        if (GetEnvironmentVariableW(L"CCX_GPU_LOG", path, length) == length-1)
            file = _wfsopen(path, L"a", _SH_DENYNO);
    }
    const char* method = report.method ? report.method : "unselected";
    if (file) {
        // The reason is printed separately to stdout to keep this record JSON-safe.
        std::fprintf(file, "{\"event\":\"%s\",\"method\":\"%s\",\"n\":%d,\"nnz\":%d,"
            "\"seconds\":%.9g,\"iterations\":%d,\"backward_error\":%.17g,\"componentwise\":%.17g}\n",
            event, method, n, nnz, report.seconds, report.iterations, report.normwise, report.componentwise);
        std::fclose(file);
    }
    std::printf("[CCX-GPU-FP64] %s method=%s n=%d nnz=%d time=%.6f iterations=%d"
        " backward_error=%.3e componentwise=%.3e%s%s\n",
        event, method, n, nnz, report.seconds, report.iterations, report.normwise,
        report.componentwise, reason ? " reason=" : "", reason ? reason : "");
    std::fflush(stdout);
}

void* module_anchor() { return nullptr; }

HMODULE load_sibling(const wchar_t* name) {
    HMODULE own = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
        GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&module_anchor), &own))
        return nullptr;
    std::wstring path(32768, L'\0');
    const DWORD length = GetModuleFileNameW(own, path.data(), DWORD(path.size()));
    if (!length || length >= path.size()) return nullptr;
    path.resize(length);
    const size_t last = path.find_last_of(L"\\/");
    if (last == std::wstring::npos) return nullptr;
    path.resize(last+1);
    path += name;
    return LoadLibraryExW(path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
}

struct Legacy {
    Pardiso pardiso;
    ThreadFn threads;
};
const Legacy& inherited() {
    static const Legacy api = [] {
        const auto choice = option(L"CCX_RTX_ENGINE");
        const wchar_t* lib=choice==L"gmres"?L"ccxgpu_gmres.dll":
            choice==L"fp64"?L"ccxgpu_fp64.dll":L"ccxgpu_inherited.dll";
        const HMODULE dll = load_sibling(lib);
        if (!dll) throw std::runtime_error("cannot load selected co-located GPU engine");
        const auto pardiso = reinterpret_cast<Pardiso>(GetProcAddress(dll, "pardiso_"));
        const auto threads = reinterpret_cast<ThreadFn>(GetProcAddress(dll, "MKL_Domain_Set_Num_Threads"));
        if (!pardiso || !threads) throw std::runtime_error("inherited ccxgpu.dll exports are missing");
        return Legacy{pardiso, threads};
    }();
    return api;
}

struct Accelerator {
    IterativeCreate create = nullptr;
    IterativeSolve solve = nullptr;
    IterativeDestroy destroy = nullptr;
};
const Accelerator& accelerated() {
    static const Accelerator api = [] {
        const HMODULE dll = load_sibling(L"ccxgpu_fp64_iterative.dll");
        if (!dll) return Accelerator{};
        return Accelerator{
            reinterpret_cast<IterativeCreate>(GetProcAddress(dll, "ccx_iterative_create")),
            reinterpret_cast<IterativeSolve>(GetProcAddress(dll, "ccx_iterative_solve")),
            reinterpret_cast<IterativeDestroy>(GetProcAddress(dll, "ccx_iterative_destroy"))};
    }();
    return api;
}

enum Method { disabled, block_ic, spectral, automatic };
struct Policy {
    Method method = disabled;
    int minimum = 10000;
    int threads = 8;
    int seconds = 12;
    unsigned long long device_reserve = 0;
    unsigned long long device_cap = 0;
    unsigned long long host_reserve = 0;
    bool operator==(const Policy& other) const {
        return method == other.method && minimum == other.minimum && threads == other.threads &&
            seconds == other.seconds && device_reserve == other.device_reserve &&
            device_cap == other.device_cap && host_reserve == other.host_reserve;
    }
};

bool physically_certified() {
    const auto kind = option(L"CCX_CERTIFIED_CLASS");
    return kind == L"elastic_spd" || kind == L"cartesian_c3d8";
}

Policy policy() {
    Policy out;
    if (!flag(L"CCX_USE_CUDSS") || !physically_certified() ||
        GetEnvironmentVariableW(L"CCX_V100_CAPTURE_DIR", nullptr, 0) != 0)
        return out;
    const auto mode = option(L"CCX_CAPACITY_MODE");
    if (!mode.empty() && mode != L"auto" && mode != L"normal" && mode != L"fixed75" && mode != L"adaptive")
        return out;
    const auto requested = option(L"CCX_V100_ITERATIVE");
    if (requested == L"block_ic") out.method = block_ic;
    else if (requested == L"spectral") out.method = spectral;
    else if (requested.empty() || requested == L"auto") out.method = automatic;
    else return out;
    if (option(L"CCX_CERTIFIED_CLASS") != L"cartesian_c3d8") {
        if (out.method == spectral) out.method = disabled;
        // On irregular solids the measured direct SPD solve beats cold IC(0).
        if (out.method == automatic) out.method = disabled;
    }
    out.minimum = int(count_option(L"CCX_V100_ITERATIVE_MIN_N", 10000, 1, INT_MAX));
    out.threads = int(count_option(L"OMP_NUM_THREADS", 8, 1, 64));
    out.seconds = int(count_option(L"CCX_V100_ITERATIVE_TIME_SECONDS", 12, 1, 180));
    out.device_reserve = count_option(L"CCX_MEMORY_DEVICE_RESERVE_BYTES",
        count_option(L"CCX_CAPACITY_DEVICE_RESERVE_MIB", 768, 1, 16384)*mib, 1, ULLONG_MAX/2);
    out.device_reserve += count_option(L"CCX_MEMORY_WORKSPACE_BYTES",
        count_option(L"CCX_CAPACITY_FUTURE_DEVICE_MIB", 256, 1, 16384)*mib, 1, ULLONG_MAX/2);
    out.device_cap = count_option(L"CCX_CAPACITY_DEVICE_LIMIT_BYTES", 0, 1, ULLONG_MAX);
    out.host_reserve = count_option(L"CCX_CAPACITY_HOST_RESERVE_GIB", 6, 6, 64)*gib;
    return out;
}

struct MatrixCopy {
    std::vector<int> row, col;
    std::vector<double> val;
    int type = 0, phase12_nrhs = 1;
    Policy saved_policy;

    bool same(int n, int mtype, int nz, const int* ia, const int* ja, const double* a, const Policy& p) const {
        return mtype == type && p == saved_policy && row.size() == size_t(n)+1 &&
            col.size() == size_t(nz) &&
            std::memcmp(row.data(), ia, sizeof(int)*(size_t(n)+1)) == 0 &&
            std::memcmp(col.data(), ja, sizeof(int)*size_t(nz)) == 0 &&
            std::memcmp(val.data(), a, sizeof(double)*size_t(nz)) == 0;
    }
};

struct Bridge {
    MatrixCopy matrix;
    void* gpu = nullptr;
    void* owner = nullptr;
    bool active = false;
    int n = 0;
    const char* method = nullptr;

    void clear() {
        if (gpu) accelerated().destroy(gpu);
        gpu = nullptr;
        method = nullptr;
        active = false;
        owner = nullptr;
        n = 0;
        matrix = MatrixCopy{};
    }
};

std::mutex solver_mutex;
Bridge& bridge() {
    // Never invoke CUDA or module destructors under the DLL loader lock.
    static Bridge* session = new Bridge;
    return *session;
}

struct Call {
    void* pt;
    const int *maxfct, *mnum, *mtype, *phase, *n;
    const double* a;
    const int *ia, *ja;
    int* perm;
    const int* nrhs;
    int* iparm;
    const int* msglvl;
    double *b, *x;
    int* error;

    void forward() const {
        // The launcher scopes SPD to a recognized job. Unexpected matrix types
        // receive the inherited GENERAL solver. Both DLLs use the shared UCRT.
        const bool clear_spd = flag(L"CCX_CAPACITY_CERTIFIED_SPD") &&
            (!physically_certified() || (*mtype != -2 && *mtype != 2));
        if (clear_spd && _putenv_s("CCX_CAPACITY_CERTIFIED_SPD", "0") != 0)
            throw std::runtime_error("cannot select safe GENERAL fallback");
        inherited().pardiso(pt, maxfct, mnum, mtype, phase, n, a, ia, ja,
                           perm, nrhs, iparm, msglvl, b, x, error);
        if (clear_spd && _putenv_s("CCX_CAPACITY_CERTIFIED_SPD", "1") != 0)
            throw std::runtime_error("cannot restore the certified solver setting");
    }
};

void forward_solve(const Call& c) {
    // Capacity cuDSS analyzes one dense column. Keep that inherited factor
    // and submit each certified RHS separately before publishing any result.
    if (*c.nrhs <= 1 || !flag(L"CCX_USE_CUDSS") || !physically_certified() ||
        (*c.mtype != -2 && *c.mtype != 2) || option(L"CCX_CAPACITY_MODE").empty() ||
        GetEnvironmentVariableW(L"CCX_V100_CAPTURE_DIR", nullptr, 0) != 0) {
        c.forward();
        return;
    }
    if (!c.b || !c.x || *c.n < 1 || *c.nrhs > 4096)
        throw std::runtime_error("invalid certified cuDSS RHS vectors");
    std::vector<double> stage(size_t(*c.nrhs)*(*c.n));
    const int single_rhs = 1;
    Call column = c;
    column.nrhs = &single_rhs;
    for (int i = 0; i < *c.nrhs; ++i) {
        const size_t offset = size_t(i)*(*c.n);
        column.b = c.b+offset;
        column.x = stage.data()+offset;
        column.forward();
        if (*c.error != 0) return;
    }
    std::copy(stage.begin(), stage.end(), c.x);
}

int validated_nnz(const Call& c) {
    if (!c.a || !c.ia || !c.ja || *c.n < 1) return 0;
    const int base = c.ia[0], dim = *c.n;
    if (base != 0 && base != 1) return 0;
    const int64_t nz = int64_t(c.ia[dim])-base;
    if (nz < dim || 2*nz-dim >= INT_MAX) return 0;
    for (int i = 0; i < dim; ++i) {
        const int64_t start = int64_t(c.ia[i])-base, stop = int64_t(c.ia[i+1])-base;
        if (start < 0 || stop <= start || stop > nz ||
            c.ja[start] != i+base || !(c.a[start] > 0))
            return 0;
        int last = i;
        for (int64_t k = start; k < stop; ++k) {
            const int64_t col = int64_t(c.ja[k])-base;
            if (col >= dim || (k != start && col <= last) || !std::isfinite(c.a[k]))
                return 0;
            last = int(col);
        }
    }
    return int(nz);
}

bool has_host_room(int n, int nz, const Policy& policy) {
    MEMORYSTATUSEX memory{};
    memory.dwLength = sizeof(memory);
    if (!GlobalMemoryStatusEx(&memory)) return false;
    const auto available = std::min(memory.ullAvailPhys, memory.ullAvailPageFile);
    const auto required = (policy.method == spectral ? 40ULL : 72ULL)*nz + 96ULL*n + 32*mib;
    return available > policy.host_reserve && available - policy.host_reserve > required;
}

void prepare(Bridge& state, const Call& c) {
    const auto start = Clock::now();
    const Policy settings = policy();
    const int dim = *c.n;
    if (settings.method == disabled || dim < settings.minimum ||
        (*c.mtype != -2 && *c.mtype != 2) || *c.maxfct != 1 || *c.mnum != 1) {
        state.clear();
        c.forward();
        return;
    }

    char reason[256]{};
    int nz = 0;
    try {
        // Exact snapshots, including coefficient bits, are the sole reuse key.
        // Compare before scanning new coefficients on the usual unchanged path.
        if (state.gpu && c.ia && c.ja && c.a &&
            (c.ia[0] == 0 || c.ia[0] == 1) &&
            int64_t(c.ia[dim])-c.ia[0] > 0 && int64_t(c.ia[dim])-c.ia[0] < INT_MAX) {
            nz = c.ia[dim]-c.ia[0];
            if (!flag(L"CCX_GPU_DISABLE_REUSE") && !flag(L"CCX_FP64_DISABLE_VALUE_REUSE") &&
                state.matrix.same(dim, *c.mtype, nz, c.ia, c.ja, c.a, settings)) {
                state.owner = c.pt;
                state.active = true;
                state.matrix.phase12_nrhs = *c.nrhs;
                *c.error = 0;
                log("iterative_factor_reused_exact_values", dim, nz,
                    {state.method, 0, -1, -1, elapsed(start)});
                return;
            }
        }
        state.clear();
        nz = validated_nnz(c);
        if (!nz) throw std::runtime_error("matrix is outside certified packed upper CSR contract");
        if (!has_host_room(dim, nz, settings))
            throw std::runtime_error("iterative host capacity reserve");
        const auto& api = accelerated();
        if (!api.create || !api.solve || !api.destroy)
            throw std::runtime_error("optional iterative CUDA DLL unavailable");
        state.matrix.row.assign(c.ia, c.ia+size_t(dim)+1);
        state.matrix.col.assign(c.ja, c.ja+nz);
        state.matrix.val.assign(c.a, c.a+nz);
        state.matrix.type = *c.mtype;
        state.matrix.phase12_nrhs = *c.nrhs;
        state.matrix.saved_policy = settings;

        const auto attempt = [&](Method method) {
            IterativeReport report{};
            state.gpu = api.create(dim, method, state.matrix.row.data(), state.matrix.col.data(),
                state.matrix.val.data(), settings.threads, settings.device_reserve, settings.device_cap,
                settings.seconds, reason, sizeof(reason), &report);
            if (state.gpu) state.method = report.method;
        };

        if (settings.method == automatic || settings.method == spectral) {
            attempt(spectral);
            if (!state.gpu && settings.method == automatic) {
                log("iterative_spectral_rejected", dim, nz,
                    {"v100_spectral", 0, -1, -1, elapsed(start)}, reason);
                attempt(block_ic);
            }
        } else {
            attempt(block_ic);
        }
        if (!state.gpu) throw std::runtime_error(reason);
        state.owner = c.pt;
        state.n = dim;
        state.active = true;
        *c.error = 0;
        log("iterative_factor_ready", dim, nz, {state.method, 0, -1, -1, elapsed(start)});
    } catch (const std::exception& e) {
        state.clear();
        log("iterative_factor_fallback", dim, nz, {nullptr, 0, -1, -1, elapsed(start)}, e.what());
        c.forward();
    }
}

void restore_direct(Bridge& state, const Call& c) {
    // Move the snapshots out without changing any backing addresses, destroy
    // the device state before cuDSS requests memory, and replay factorization.
    auto matrix = std::move(state.matrix);
    state.clear();
    const int factor_phase = 12;
    Call factor = c;
    factor.phase = &factor_phase;
    factor.nrhs = &matrix.phase12_nrhs;
    factor.a = matrix.val.data();
    factor.ia = matrix.row.data();
    factor.ja = matrix.col.data();
    factor.b = nullptr;
    factor.x = nullptr;
    factor.forward();
    if (*c.error == 0) {
        Call solve = c;
        solve.a = factor.a;
        solve.ia = factor.ia;
        solve.ja = factor.ja;
        forward_solve(solve);
    }
}

void solve(Bridge& state, const Call& c) {
    if (state.owner != c.pt || state.n != *c.n || state.matrix.type != *c.mtype ||
        *c.maxfct != 1 || *c.mnum != 1)
        throw std::runtime_error("mismatched iterative PARDISO session");
    const int nz = int(state.matrix.col.size()), dim = state.n;
    IterativeReport report{state.method, 0, -1, -1, 0};
    char reason[256]{};
    try {
        if (!c.b || !c.x || *c.nrhs < 1 || *c.nrhs > 4096)
            throw std::runtime_error("invalid iterative PARDISO vectors");
        const size_t count = size_t(*c.nrhs)*dim;
        MEMORYSTATUSEX memory{};
        memory.dwLength = sizeof(memory);
        if (!GlobalMemoryStatusEx(&memory) || count > std::numeric_limits<size_t>::max()/sizeof(double)
            || count*sizeof(double) > memory.ullAvailPageFile)
            throw std::runtime_error("iterative RHS staging exceeds available memory");
        // Stage all RHS outputs. This also handles b and x pointing at the same
        // memory or partially overlapping. Legacy receives untouched inputs.
        std::vector<double> candidate(count);
        if (!accelerated().solve(state.gpu, c.b, candidate.data(), *c.nrhs,
                                 reason, sizeof(reason), &report))
            throw std::runtime_error(reason);
        std::copy(candidate.begin(), candidate.end(), c.x);
        *c.error = 0;
        log("solve_verified", dim, nz, report);
        auto component = report;
        component.normwise = report.componentwise;
        component.seconds = 0;
        log("componentwise_verified", dim, nz, component);
        return;
    } catch (const std::exception& e) {
        log("iterative_solve_fallback", dim, nz, report, e.what());
    }
    restore_direct(state, c);
}

[[noreturn]] void fatal(const char* message, int* error = nullptr) {
    if (error) *error = -999;
    std::fprintf(stderr, "[CCX-GPU-FP64] FATAL: %s\n", message);
    std::fflush(stderr);
    ExitProcess(222);
}
}

extern "C" __declspec(dllexport) int __cdecl MKL_Domain_Set_Num_Threads(int threads, int domain) {
    try {
        return inherited().threads(threads, domain);
    } catch (const std::exception& e) {
        fatal(e.what());
    }
}

extern "C" __declspec(dllexport) void __cdecl pardiso_(
    void* pt, const int* maxfct, const int* mnum, const int* mtype, const int* phase,
    const int* n, const double* a, const int* ia, const int* ja, int* perm, const int* nrhs,
    int* iparm, const int* msglvl, double* b, double* x, int* error) {
    try {
        if (!maxfct || !mnum || !mtype || !phase || !n || !nrhs || !error)
            throw std::runtime_error("invalid LP64 PARDISO control argument");
        std::lock_guard<std::mutex> lock(solver_mutex);
        const Call c{pt, maxfct, mnum, mtype, phase, n, a, ia, ja, perm, nrhs, iparm, msglvl, b, x, error};
        auto& current = bridge();
        if (*phase == 12) prepare(current, c);
        else if (*phase == 33 && current.active) solve(current, c);
        else if (*phase == -1 && current.active && current.owner == pt) {
            current.active = false;
            *error = 0;
            log("iterative_cache_retained", current.n, int(current.matrix.col.size()),
                {current.method, 0, -1, -1, 0});
        } else if (*phase == 33 && current.gpu) {
            throw std::runtime_error("iterative factorization was already released");
        } else if (*phase == 33) forward_solve(c);
        else c.forward();
    } catch (const std::exception& e) {
        fatal(e.what(), error);
    } catch (...) {
        fatal("unknown bridge error", error);
    }
}

