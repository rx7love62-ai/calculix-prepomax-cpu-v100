#ifndef CCX_CPU_REDUCTION_BLOCK_H
#define CCX_CPU_REDUCTION_BLOCK_H
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
/* Opt-in. Source planes/destination must be disjoint. Keep fast-math and
 * FP reassociation disabled. SIMD applies to independent output indices. */
static size_t ccx_cpu_reduction_block_size(void)
{
    const char *p = getenv("CCX_CPU_REDUCTION_BLOCK");
    unsigned value = 0;
    if (!p || !*p) return 0;
    for (; *p; ++p) {
        if (*p < '0' || *p > '9' || value > 4096U / 10U) return 0;
        value = value * 10U + (unsigned)(*p - '0');
        if (value > 4096U) return 0;
    }
    if (value < 64U || (value & (value - 1U)) != 0U) return 0;
    return (size_t)value;
}
/* Return 0 for legacy fallback. Each output retains its original plane order. */
static int ccx_cpu_reduce_blocked(double *restrict destination,
                                  const double *restrict source,
                                  size_t count, int source_threads,
                                  int add_existing, int worker_threads,
                                  int parallel_enabled)
{
    const size_t block = ccx_cpu_reduction_block_size();
    if (!block || source_threads < 1 || worker_threads < 1 ||
        count > SIZE_MAX / sizeof(double) / (size_t)source_threads) return 0;
    if (count == 0) return 1;
    #pragma omp parallel for schedule(static) num_threads(worker_threads) if(parallel_enabled)
    for (size_t start = 0; start < count; start += block) {
        const size_t end = count - start < block ? count : start + block;
        if (add_existing) {
            #pragma omp simd
            for (size_t i = start; i < end; ++i)
                destination[i] = destination[i] + source[i];
        } else {
            #pragma omp simd
            for (size_t i = start; i < end; ++i)
                destination[i] = source[i];
        }
        for (int j = 1; j < source_threads; ++j) {
            const double *plane = source + (size_t)j * count;
            #pragma omp simd
            for (size_t i = start; i < end; ++i)
                destination[i] = destination[i] + plane[i];
        }
    }
    return 1;
}
#endif
