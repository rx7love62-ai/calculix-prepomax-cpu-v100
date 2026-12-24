// MSVC x64, baseline SSE2. Never compile this file with /arch:AVX*.
#include "wall_rows.h"
#include <cstring>
#include <intrin.h>
#include <windows.h>

#if !defined(_M_X64) || defined(__AVX__)
#error Build wall_residual.cpp with MSVC x64 /arch:SSE2
#endif

namespace wall_detail {
void sse2(int n, int base, const int *rows, const int *cols,
          const double *values, const double *x, double *r)
{
    for (int i=0; i<n; ++i) one_row(i, base, rows, cols, values, x, r);
}

static bool avx2_usable()
{
#ifdef WALL_SSE2_ONLY
    return false;
#else
    // The launcher sets process environment before first use. Read the
    // Win32 value directly (this DLL uses its own statically linked CRT).
    char forced[5];
    if (GetEnvironmentVariableA("CCX_CPU_WALL_SIMD", forced, sizeof forced) == 4 &&
        _stricmp(forced, "sse2") == 0) return false;
    int regs[4];
    __cpuid(regs, 0);
    if (regs[0] < 7) return false;
    __cpuidex(regs, 1, 0);
    // FMA3 is required by the caller's compensated path, not by the
    // ordered residual kernel below. Never infer FMA support from AVX2.
    constexpr int required = (1<<12) | (1<<26) | (1<<27) | (1<<28); // FMA, XSAVE, OSXSAVE, AVX
    if ((regs[2] & required) != required) return false;
    if ((_xgetbv(0) & 6u) != 6u) return false; // XMM and YMM enabled by OS
    __cpuidex(regs, 7, 0);
    return (regs[1] & (1<<5)) != 0;
#endif
}

static Kernel *selected()
{
    static Kernel *const fn = avx2_usable() ? avx2 : sse2;
    return fn;
}
}

extern "C" const char *wall_isa(void)
{
    return wall_detail::selected() == wall_detail::avx2 ? "AVX2" : "SSE2";
}

extern "C" void wall_residual(int n, int base, const int *rows, const int *cols,
                               const double *values, const double *b,
                               const double *x, double *r)
{
    if (n <= 0) return;
    std::memcpy(r, b, sizeof(*r) * static_cast<size_t>(n));
    wall_detail::selected()(n, base, rows, cols, values, x, r);
}
