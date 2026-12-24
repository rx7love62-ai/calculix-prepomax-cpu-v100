/* Native Windows LP64 dynamic adapter for an existing PARDISO-compatible DLL.
 * Keep numerical arguments unchanged. No CUDA code or solver is implemented here.
 * The CPU build loads its colocated ccx_cpu.dll only.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
#include "CalculiX.h"

typedef char ccx_native_int_must_be_32_bit[(sizeof(ITG) == 4) ? 1 : -1];
typedef char ccx_native_double_must_be_64_bit[(sizeof(double) == 8) ? 1 : -1];
typedef char ccx_native_context_must_be_64_bit[(sizeof(long long) == 8) ? 1 : -1];

typedef void (__cdecl *CCXPardisoFn)(void *, const int *, const int *, const int *, const int *,
                                    const int *, const double *, const int *, const int *, int *,
                                    const int *, int *, const int *, double *, double *, int *);
typedef int (__cdecl *CCXThreadFn)(int, int);

static INIT_ONCE backend_once = INIT_ONCE_STATIC_INIT;
static HMODULE backend_module;
static CCXPardisoFn backend_pardiso;
static CCXThreadFn backend_threads;

static void fail_backend(const char *message) {
    fprintf(stderr, "[CCX-native] %s (Windows error %lu)\n", message, (unsigned long)GetLastError());
    fflush(stderr);
    ExitProcess(222);
}

static BOOL CALLBACK load_backend(PINIT_ONCE once, PVOID parameter, PVOID *context) {
    wchar_t path[32768];
    DWORD len;
    (void)once; (void)parameter; (void)context;
    /* Private CPU-only runtime. Never accept an injected external provider. */
    len = GetModuleFileNameW(NULL, path, 32768);
    if (len==0 || len>=32750) fail_backend("Cannot resolve CPU guard");
    wchar_t *slash=wcsrchr(path,L'\\');
    if (!slash) fail_backend("Invalid module path");
    wcscpy(slash+1,L"ccx_cpu.dll");
    /* Load dependencies using the CPU library directory and the system path. */
    backend_module = LoadLibraryExW(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!backend_module) fail_backend("Cannot load selected backend DLL");
    backend_pardiso = (CCXPardisoFn)GetProcAddress(backend_module, "pardiso_");
    backend_threads = (CCXThreadFn)GetProcAddress(backend_module, "MKL_Domain_Set_Num_Threads");
    if (!backend_pardiso || !backend_threads) fail_backend("Backend DLL does not expose the required LP64 API");
    fprintf(stderr, "[CCX-native] PARDISO LP64 backend loaded; threads and numerical arguments are forwarded unchanged.\n");
    fflush(stderr);
    /* Keep loaded for process lifetime, just like the existing solver bridge. */
    return TRUE;
}

static void ensure_backend(void) {
    if (!InitOnceExecuteOnce(&backend_once, load_backend, NULL, NULL))
        fail_backend("Backend initialization failed");
}

void ccx_preview_context(int nk,int mt,int n,const int *map,
                         const double *coords,const double *rhs) {
    typedef void (__cdecl *Preview)(int,int,int,const int*,const double*,const double*);
    ensure_backend();
    Preview notify=(Preview)GetProcAddress(backend_module,"ccx_preview_context");
    if(notify)notify(nk,mt,n,map,coords,rhs);
}

void ccx_native_global_mesh(int nk, int ne0, int neq, const int *ipkon,
                            const int *kon, const char *lakon,
                            const int *nactdof, const double *co) {
    typedef void (__cdecl *CCXGlobalMeshFn)(int, int, int, const int *, const int *,
                                            const char *, const int *, const double *);
    ensure_backend();
    CCXGlobalMeshFn mesh = (CCXGlobalMeshFn)GetProcAddress(backend_module, "ccx_global_mesh");
    if (mesh) mesh(nk, ne0, neq, ipkon, kon, lakon, nactdof, co);
}

int mkl_domain_set_num_threads(int threads, int domain) {
    ensure_backend();
    return backend_threads(threads, domain);
}

void pardiso_(long long *pt, ITG *maxfct, ITG *mnum, ITG *mtype, ITG *phase,
              ITG *n, double *a, ITG *ia, ITG *ja, ITG *perm, ITG *nrhs,
              ITG *iparm, ITG *msglvl, double *b, double *x, ITG *error) {
    ensure_backend();
    backend_pardiso(pt, maxfct, mnum, mtype, phase, n, a, ia, ja, perm, nrhs,
                    iparm, msglvl, b, x, error);
    if (*error != 0) {
        fprintf(stderr, "[CCX-native] PARDISO returned error %d in phase %d; stopping.\n", *error, *phase);
        fflush(stderr);
        ExitProcess(222);
    }
}
