#ifndef CCX_CSR_CACHED_H
#define CCX_CSR_CACHED_H
/* Experimental LP64, inputformat=1, structurally symmetric native conversion.
 * The caller owns one-shot outputs. This object owns retained outputs.
 * Do not release retained outputs in pardiso_cleanup: detach those aliases.
 * Values are always refreshed. Only the exact sparsity/permutation is reused.
 * No floating-point arithmetic, hashing or approximate equality.
 * Optional row-parallel refresh only copies independent byte ranges.
 * Existing pardiso globals are already single-instance / non-reentrant.
 * c and reused must be non-NULL. No prior solve may be active on entry.
 * Callers must neither free nor modify the cache-owned output arrays. */
#include "ccx_csr_linear.h"

typedef struct {
    ITG n, nz, stride;
    ITG *rowptr, *columns, *icol, *jq, *irow, *lower_source;
    double *values;
} CCXNativeCSRCache;

static void ccx_native_csr_cache_clear(CCXNativeCSRCache *c) {
    CCX_CSR_FREE(c->rowptr); CCX_CSR_FREE(c->columns);
    CCX_CSR_FREE(c->values); CCX_CSR_FREE(c->icol);
    CCX_CSR_FREE(c->jq); CCX_CSR_FREE(c->irow);
    CCX_CSR_FREE(c->lower_source);
    memset(c, 0, sizeof(*c));
}

static int ccx_native_csr_cached(CCXNativeCSRCache *c,
        ITG n, ITG nz, ITG stride, const ITG *icol, const ITG *irow,
        const ITG *jq, const double *ad, const double *au,
        ITG **out_ptr, ITG **out_col, double **out_val, int *reused) {
    size_t r, p, q, first, count, source_pos;
    ITG *cursor = NULL;
    CCXNativeCSRCache next = {0};
    int status;
    *reused = 0;
    if (c->rowptr && n == c->n && nz == c->nz && stride == c->stride &&
        icol && jq && ad && out_ptr && out_col && out_val &&
        (nz == 0 || (irow && au)) &&
        !memcmp(icol, c->icol, (size_t)n * sizeof(ITG)) &&
        !memcmp(jq, c->jq, ((size_t)n + 1) * sizeof(ITG)) &&
        (nz == 0 || !memcmp(irow, c->irow, (size_t)nz * sizeof(ITG)))) {
        const char *parallel_env=getenv("CCX_NATIVE_CSR_PARALLEL");
        const char *thread_env=getenv("CCX_REDUCTION_THREADS");
        int workers=thread_env?atoi(thread_env):8;
        if(workers<1||workers>32) workers=8;
        int parallel=parallel_env && !strcmp(parallel_env,"1") && n>=65536;
        #pragma omp parallel for schedule(static) num_threads(workers) if(parallel) private(q,count,p,first,source_pos)
        for (r = 0; r < (size_t)n; ++r) {
            /* Exact prefix of lower entries; derived from the immutable CSR.
             * Removes the loop-carried counter without changing any copy. */
            source_pos=(size_t)c->rowptr[r]-r-(size_t)c->jq[r];
            q = (size_t)c->rowptr[r] - 1;
            count = (size_t)(c->rowptr[r+1] - c->rowptr[r] - 1 - icol[r]);
            for (p = 0; p < count; ++p)
                memcpy(c->values + q++, au + c->lower_source[source_pos++],
                       sizeof(double));
            memcpy(c->values + q++, ad + r, sizeof(double));
            first = (size_t)jq[r] - 1;
            if (icol[r])
                memcpy(c->values + q, au + (size_t)stride + first,
                       (size_t)icol[r] * sizeof(double));
        }
        *out_ptr = c->rowptr; *out_col = c->columns; *out_val = c->values;
        *reused = 1;
        return 1;
    }

    /* Different dimensions, pointers with missing input, or ANY changed
     * structural content invalidate the cache before the validated converter. */
    ccx_native_csr_cache_clear(c);
    status = ccx_csr_linear(n, nz, stride, icol, irow, jq, ad, au,
                           out_ptr, out_col, out_val);
    if (status != 1) return status;

    /* If optional metadata cannot be allocated, keep the already valid
     * one-shot conversion. Never route this case into the old sort converter. */
    next.icol = (ITG *)CCX_CSR_MALLOC((size_t)n * sizeof(ITG));
    next.jq = (ITG *)CCX_CSR_MALLOC(((size_t)n + 1) * sizeof(ITG));
    cursor = (ITG *)CCX_CSR_MALLOC((size_t)n * sizeof(ITG));
    if (nz) {
        next.irow = (ITG *)CCX_CSR_MALLOC((size_t)nz * sizeof(ITG));
        next.lower_source = (ITG *)CCX_CSR_MALLOC((size_t)nz * sizeof(ITG));
    }
    if (!next.icol || !next.jq || !cursor ||
        (nz && (!next.irow || !next.lower_source))) {
        CCX_CSR_FREE(cursor);
        ccx_native_csr_cache_clear(&next);
        return 1;
    }
    memcpy(next.icol, icol, (size_t)n * sizeof(ITG));
    memcpy(next.jq, jq, ((size_t)n + 1) * sizeof(ITG));
    if (nz) memcpy(next.irow, irow, (size_t)nz * sizeof(ITG));

    /* Number of preceding LOWER entries:
     * all preceding CSR entries - preceding diagonals - preceding upper
     * entries = (rowptr[r]-1) - r - (jq[r]-1).
     * Ascending source columns yield exactly the original lower CSR order. */
    for (r = 0; r < (size_t)n; ++r)
        cursor[r] = (*out_ptr)[r] - (ITG)r - jq[r];
    for (r = 0; r < (size_t)n; ++r)
        for (p = (size_t)jq[r] - 1; p < (size_t)jq[r+1] - 1; ++p)
            next.lower_source[cursor[(size_t)irow[p]-1]++] = (ITG)p;
    CCX_CSR_FREE(cursor);
    next.n = n; next.nz = nz; next.stride = stride;
    next.rowptr = *out_ptr; next.columns = *out_col; next.values = *out_val;
    *c = next;
    return 1;
}
#endif
