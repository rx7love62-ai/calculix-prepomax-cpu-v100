/* A certified candidate stays optional. The main guard checks the original FP64
   backward error again before it publishes anything. */
typedef int (__cdecl *GridSolve)(int n, int base, const int *rows, const int *cols,
    const double *a, const double *b, double *x, uint64_t allowance, int maxit, int threads,
    double *relative, double *componentwise, int *iterations);

static GridSolve find_cpu_grid(void)
{
    static bool attempted;
    static GridSolve function;
    if (attempted) return function;
    attempted = true;

    HMODULE owner;
    wchar_t path[MAX_PATH];
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (const wchar_t *)&mutex, &owner)) return NULL;
    const DWORD length = GetModuleFileNameW(owner, path, ARRAYSIZE(path));
    if (!length || length >= ARRAYSIZE(path)) return NULL;
    wchar_t *const filename = wcsrchr(path, L'\\');
    if (!filename || wcscpy_s(filename + 1, ARRAYSIZE(path) - (size_t)(filename + 1 - path),
                             L"ccx_cpu_grid.dll")) return NULL;
    const DWORD attributes = GetFileAttributesW(path);
    if (attributes == INVALID_FILE_ATTRIBUTES ||
        (attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) return NULL;
    const HMODULE module = LoadLibraryExW(path, NULL,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!module) return NULL;
    function = (GridSolve)GetProcAddress(module, "ccx_grid_solve_v1");
    if (!function) FreeLibrary(module);
    return function;
}

static bool try_cpu_grid(const Call *c, uint64_t allowance, int maximum)
{
    if (!grid_requested) return false;
    const GridSolve run = find_cpu_grid();
    if (!run) {
        record("CPU_GRID factor=%llu used=0 reason=library_unavailable", matrix.sequence);
        return false;
    }

    double relative = INFINITY, componentwise = INFINITY;
    int iterations = 0;
    const ULONGLONG start = GetTickCount64();
    const int status = run(matrix.n, matrix.base, c->rows, c->columns, c->values, c->b, c->x,
                           allowance, maximum, effective_threads, &relative, &componentwise, &iterations);
    const bool used = status == 1 && isfinite(relative) && relative <= ICCG_RELATIVE_LIMIT &&
                      isfinite(componentwise) && componentwise <= BACKWARD_LIMIT &&
                      relative >= 0.0 && componentwise >= 0.0 && iterations >= 0 && iterations <= maximum;
    record("CPU_GRID factor=%llu used=%d status=%d iterations=%d relative=%.17g "
           "componentwise=%.17g elapsed_ms=%llu", matrix.sequence, used, status, iterations,
           relative, componentwise, GetTickCount64() - start);
    return used;
}
