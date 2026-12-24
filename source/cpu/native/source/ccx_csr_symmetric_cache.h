#ifndef CCX_CSR_SYMMETRIC_CACHE_H
#define CCX_CSR_SYMMETRIC_CACHE_H
/* Exact LP64 symmetric conversion cache. All buffers belong to this object.
 * Only sigma==0 is eligible at the caller. Pattern AND numeric comparisons
 * use complete bytes; no hashes or addresses stand in for equality.
 * On decline, no output aliases are written and the old converter may run.
 * The PARDISO bridge must treat its input CSR as immutable (existing contract).
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#ifndef CCX_SYM_ALLOC
#define CCX_SYM_ALLOC malloc
#define CCX_SYM_FREE free
#endif
/* Only store PARDISO CSR. No second snapshot of indices or numeric values.
   The CPU provider treats these arrays as read-only. Revalidate row boundaries
   before indexing the previous copy. Each worker owns a disjoint output row. */
typedef struct {
    ITG n,nz;
    ITG *ptr,*col;
    double *values;
} CCXSymmetricCSRCache;
static void ccx_sym_clear(CCXSymmetricCSRCache *c) {
    CCX_SYM_FREE(c->ptr);CCX_SYM_FREE(c->col);CCX_SYM_FREE(c->values);
    memset(c,0,sizeof(*c));
}
static int ccx_sym_cached(CCXSymmetricCSRCache *c,ITG n,ITG nz,
        const ITG *counts,const ITG *rows,const double *ad,const double *au,
        ITG **out_ptr,ITG **out_col,double **out_values,int *reuse) {
    *reuse=0;
    if (sizeof(ITG)!=4 || n<=0 || nz<0 || !counts || !ad || !out_ptr || !out_col ||
        !out_values || (nz && (!rows || !au)) || (uint64_t)n+(uint64_t)nz>=INT_MAX) goto fail;
    const size_t total=(size_t)n+nz;
    const size_t bytes=12*total+4*((size_t)n+1);
    if(bytes>3ULL*1024*1024*1024)goto fail;
    int same=c->ptr && c->n==n && c->nz==nz;
    if(!same) {
        ccx_sym_clear(c);
        c->ptr=CCX_SYM_ALLOC(((size_t)n+1)*sizeof(ITG));
        c->col=CCX_SYM_ALLOC(total*sizeof(ITG));
        c->values=CCX_SYM_ALLOC(total*sizeof(double));
        if(!c->ptr||!c->col||!c->values)goto fail;
        c->n=n;c->nz=nz;
    }
    c->ptr[0]=1;
    size_t src=0;
    for(int i=0;i<n;i++){
        if(counts[i]<0 || (size_t)counts[i]>(size_t)nz-src)goto fail;
        src+=counts[i];
        ITG end=(ITG)src+i+2;
        if(same && c->ptr[i+1]!=end)same=0;
        c->ptr[i+1]=end;
    }
    if(src!=(size_t)nz)goto fail;
    int changed=0,bad=0;
    const char *s=getenv("CCX_REDUCTION_THREADS");
    int workers=s?atoi(s):1;if(workers<1||workers>32)workers=1;
    #pragma omp parallel for schedule(static) num_threads(workers) if(n>=65536) reduction(|:bad,changed)
    for(int i=0;i<n;i++){
        size_t q=(size_t)c->ptr[i]-1,p=q-(size_t)i,len=counts[i];
        if(!same || (len&&memcmp(c->col+q+1,rows+p,len*sizeof(ITG)))){
            ITG prev=i+1;
            for(size_t k=0;k<len;k++){
                ITG v=rows[p+k];if(v<=prev||v>n)bad=1;prev=v;
            }
            c->col[q]=i+1;
            if(len)memcpy(c->col+q+1,rows+p,len*sizeof(ITG));
            changed|=2;
        }
        if(!same || memcmp(c->values+q,ad+i,sizeof(double)) ||
           (len&&memcmp(c->values+q+1,au+p,len*sizeof(double)))){
            memcpy(c->values+q,ad+i,sizeof(double));
            if(len)memcpy(c->values+q+1,au+p,len*sizeof(double));
            changed|=1;
        }
    }
    if(bad)goto fail;
    *reuse=(changed&2)?0:((changed&1)?1:2);
    *out_ptr=c->ptr;*out_col=c->col;*out_values=c->values;
    return 1;
fail:
    ccx_sym_clear(c);return 0;
}
#endif
