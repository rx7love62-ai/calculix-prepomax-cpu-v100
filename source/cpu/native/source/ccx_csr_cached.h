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
    ITG *rowptr, *columns, *jq, *lower_source;
    double *values;
} CCXNativeCSRCache;

static void ccx_native_csr_cache_clear(CCXNativeCSRCache *c) {
    CCX_CSR_FREE(c->rowptr); CCX_CSR_FREE(c->columns);
    CCX_CSR_FREE(c->values);
    CCX_CSR_FREE(c->jq);
    CCX_CSR_FREE(c->lower_source);
    memset(c, 0, sizeof(*c));
}

/* Stored CSR includes an exact, contiguous copy of each column of input
   irow as the suffix of the corresponding row. Validate jq first to bound
   every range, then counts and all indices. No pattern hashes. */
static int ccx_native_exact(const CCXNativeCSRCache *c, const ITG *counts, const ITG *rows,
                            const ITG *jq) {
    if(memcmp(c->jq,jq,((size_t)c->n+1)*sizeof(ITG)))return 0;
    const char *t=getenv("CCX_REDUCTION_THREADS");
    int workers=t?atoi(t):1,diff=0;if(workers<1||workers>32)workers=1;
    #pragma omp parallel for schedule(static) num_threads(workers) reduction(|:diff) if(c->n>=65536)
    for(int r=0;r<c->n;r++) {
        const ITG count=jq[r+1]-jq[r];
        if(counts[r]!=count || (count && memcmp(c->columns+(c->rowptr[r+1]-1-count),
                   rows+(jq[r]-1),(size_t)count*sizeof(ITG))))diff=1;
    }
    return !diff;
}

static int ccx_native_csr_cached(CCXNativeCSRCache *c,
        ITG n, ITG nz, ITG stride, const ITG *icol, const ITG *irow,
        const ITG *jq, const double *ad, const double *au,
        ITG **out_ptr, ITG **out_col, double **out_val, int *reused) {
    size_t r, p, q, first, count, source_pos;
    CCXNativeCSRCache next = {0};
    int status;
    *reused = 0;
    if (c->rowptr && n == c->n && nz == c->nz && stride == c->stride &&
        icol && jq && ad && out_ptr && out_col && out_val &&
        (nz == 0 || (irow && au)) &&
        ccx_native_exact(c,icol,irow,jq)) {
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
    /* Generate the lower permutation during the original scatter, not in
       a second cursor traversal. Metadata allocation is optional. */
    if(n>0 && nz>=0 && (uint64_t)n+2ull*(uint64_t)nz<INT_MAX) {
        next.jq=(ITG*)CCX_CSR_MALLOC(((size_t)n+1)*sizeof(ITG));
        if(next.jq && nz)next.lower_source=(ITG*)CCX_CSR_MALLOC((size_t)nz*sizeof(ITG));
    }
    status=ccx_csr_linear_map(next.lower_source,n,nz,stride,icol,irow,jq,ad,au,out_ptr,out_col,out_val);
    if(status!=1 || !next.jq || (nz && !next.lower_source)){
        ccx_native_csr_cache_clear(&next);
        return status;
    }
    memcpy(next.jq,jq,((size_t)n+1)*sizeof(ITG));
    next.n = n; next.nz = nz; next.stride = stride;
    next.rowptr = *out_ptr; next.columns = *out_col; next.values = *out_val;
    *c = next;
    return 1;
}
#endif
