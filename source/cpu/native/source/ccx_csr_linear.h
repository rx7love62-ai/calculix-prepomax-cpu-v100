#ifndef CCX_CSR_LINEAR_H
#define CCX_CSR_LINEAR_H
/* LP64 CalculiX inputformat=1 conversion only. No persistent cache.
 * Columns of the lower CSC triangle are ordered and duplicate-free.
 * Output is the same sorted full CSR as the upstream two-sort conversion.
 * Return 1 on success, 0 for unsupported structure, -1 on allocation failure.
 * Output pointers are published only on success. Inputs are never written. */
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifndef CCX_CSR_MALLOC
#define CCX_CSR_MALLOC malloc
#endif
#ifndef CCX_CSR_CALLOC
#define CCX_CSR_CALLOC calloc
#endif
#ifndef CCX_CSR_FREE
#define CCX_CSR_FREE free
#endif

_Static_assert(sizeof(ITG) == 4, "Linear CSR conversion requires LP64 ITG");
_Static_assert(sizeof(double) == 8, "Linear CSR conversion requires binary64 storage");

static int ccx_csr_linear_map(ITG *source_map, ITG neq, ITG nzs, ITG nzs3,
                          const ITG *icol, const ITG *irow, const ITG *jq,
                          const double *ad, const double *au,
                          ITG **out_pointers, ITG **out_columns,
                          double **out_values) {
    size_t n, lower_n, full_n, upper_end, c, p, r, q, first, end;
    ITG previous;
    ITG *rowptr = NULL, *columns = NULL, *cursor = NULL;
    double *values = NULL;
    if (neq <= 0 || nzs < 0 || nzs3 < nzs || !icol || !jq || !ad ||
        !out_pointers || !out_columns || !out_values ||
        (nzs != 0 && (!irow || !au))) return 0;
    n = (size_t)neq;
    lower_n = (size_t)nzs;
    /* CSR's one-based final pointer must fit ITG, as must upstream indices. */
    if (n > (size_t)INT_MAX - 1 ||
        lower_n > ((size_t)INT_MAX - 1 - n) / 2) return 0;
    full_n = n + 2 * lower_n;
    if ((size_t)nzs3 > (size_t)INT_MAX - lower_n) return 0;
    upper_end = (size_t)nzs3 + lower_n;
    if (n + 1 > SIZE_MAX / sizeof(ITG) ||
        full_n > SIZE_MAX / sizeof(ITG) ||
        full_n > SIZE_MAX / sizeof(double) ||
        upper_end > SIZE_MAX / sizeof(double)) return 0;
    if (jq[0] != 1 || jq[n] != nzs + 1) return 0;
    /* Validate before any indexed scatter or numeric reads. Physical array
     * lengths are the caller's ABI contract; these checks validate all indices. */
    for (c = 0; c < n; ++c) {
        if (jq[c] < 1 || jq[c + 1] < jq[c] || jq[c + 1] > nzs + 1 ||
            icol[c] < 0 || icol[c] != jq[c + 1] - jq[c]) return 0;
        previous = (ITG)c + 1;
        for (p = (size_t)jq[c] - 1; p < (size_t)jq[c + 1] - 1; ++p) {
            if (irow[p] <= previous || irow[p] > neq) return 0;
            previous = irow[p];
        }
    }
    rowptr = (ITG *)CCX_CSR_CALLOC(n + 1, sizeof(ITG));
    cursor = (ITG *)CCX_CSR_MALLOC(n * sizeof(ITG));
    columns = (ITG *)CCX_CSR_MALLOC(full_n * sizeof(ITG));
    values = (double *)CCX_CSR_MALLOC(full_n * sizeof(double));
    if (!rowptr || !cursor || !columns || !values) goto allocation_failure;

    /* rowptr[r+1] temporarily holds the lower-triangle row count. */
    for (p = 0; p < lower_n; ++p) ++rowptr[irow[p]];
    rowptr[0] = 1;
    for (r = 0; r < n; ++r) {
        size_t next = (size_t)rowptr[r] + (size_t)rowptr[r + 1] +
                      1 + (size_t)icol[r];
        if (next > full_n + 1) goto structural_failure;
        rowptr[r + 1] = (ITG)next;
        cursor[r] = rowptr[r] - 1;
    }
    if ((size_t)rowptr[n] != full_n + 1) goto structural_failure;

    /* Visiting source columns in ascending order yields ascending lower
     * column indices in every destination row; no sorting is required. */
    for (c = 0; c < n; ++c) {
        first = (size_t)jq[c] - 1;
        end = (size_t)jq[c + 1] - 1;
        for (p = first; p < end; ++p) {
            r = (size_t)irow[p] - 1;
            q = (size_t)cursor[r];
            if (q >= (size_t)rowptr[r + 1] - 2 - (size_t)icol[r])
                goto structural_failure;
            columns[q] = (ITG)c + 1;
            if(source_map) source_map[q-r-((size_t)jq[r]-1)]=(ITG)p;
            memcpy(values + q, au + p, sizeof(double));
            ++cursor[r];
        }
    }
    for (r = 0; r < n; ++r) {
        q = (size_t)cursor[r];
        if (q != (size_t)rowptr[r + 1] - 2 - (size_t)icol[r])
            goto structural_failure;
        columns[q] = (ITG)r + 1;
        memcpy(values + q, ad + r, sizeof(double));
        ++q;
        for (p = (size_t)jq[r] - 1; p < (size_t)jq[r + 1] - 1; ++p) {
            columns[q] = irow[p];
            memcpy(values + q, au + (size_t)nzs3 + p, sizeof(double));
            ++q;
        }
        if (q != (size_t)rowptr[r + 1] - 1) goto structural_failure;
    }
    CCX_CSR_FREE(cursor);
    *out_pointers = rowptr;
    *out_columns = columns;
    *out_values = values;
    return 1;

structural_failure:
    CCX_CSR_FREE(rowptr); CCX_CSR_FREE(cursor);
    CCX_CSR_FREE(columns); CCX_CSR_FREE(values);
    return 0;
allocation_failure:
    CCX_CSR_FREE(rowptr); CCX_CSR_FREE(cursor);
    CCX_CSR_FREE(columns); CCX_CSR_FREE(values);
    return -1;
}

static int ccx_csr_linear(ITG n, ITG nz, ITG stride, const ITG *icol, const ITG *irow,
        const ITG *jq, const double *ad, const double *au, ITG **ptr, ITG **col, double **val) {
    return ccx_csr_linear_map(NULL,n,nz,stride,icol,irow,jq,ad,au,ptr,col,val);
}
#endif
