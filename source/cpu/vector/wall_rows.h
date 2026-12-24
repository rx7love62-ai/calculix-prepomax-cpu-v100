#pragma once
#include "wall_residual.h"

namespace wall_detail {
using Kernel = void(int, int, const int *, const int *, const double *,
                    const double *, double *);
Kernel sse2;
Kernel avx2;

// r[i] has received all contributions from rows < i. Strictly increasing
// upper indices guarantee that none of the remaining stores can touch it.
static __forceinline void one_row(int i, int base, const int *rows, const int *cols,
                                  const double *values, const double *x,
                                  double *__restrict r)
{
    int k = rows[i] - base;
    const int end = rows[i+1] - base;
    const double xi = x[i];
    double ri = r[i];
    if (k != end && cols[k] == i + base) ri -= values[k++] * xi;
    for (; k < end; ++k) {
        const int j = cols[k] - base;
        const double a = values[k];
        ri -= a * x[j];
        r[j] -= a * xi;
    }
    r[i] = ri;
}
}
