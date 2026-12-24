#pragma once
#include <cstddef>

struct IterativeReport {
    const char* method;
    int iterations;
    double normwise;
    double componentwise;
    double seconds;
};

using IterativeCreate = void* (__cdecl*)(int, int, const int*, const int*, const double*,
    int, unsigned long long, unsigned long long, int, char*, size_t, IterativeReport*);
using IterativeSolve = int (__cdecl*)(void*, const double*, double*, int, char*, size_t, IterativeReport*);
using IterativeDestroy = void (__cdecl*)(void*);

// The accelerator owns all data read by its CUDA handles. Its input upper CSR
// remains owned by the bridge and unmodified for the lifetime of a session.

