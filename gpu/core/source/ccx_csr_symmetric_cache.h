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
typedef struct {
    ITG n,nz;
    ITG *ptr,*col,*counts,*rows;
    double *values,*old_ad,*old_au;
} CCXSymmetricCSRCache;
static void ccx_sym_clear(CCXSymmetricCSRCache *c) {
    CCX_SYM_FREE(c->ptr); CCX_SYM_FREE(c->col);
    CCX_SYM_FREE(c->counts); CCX_SYM_FREE(c->rows);
    CCX_SYM_FREE(c->values); CCX_SYM_FREE(c->old_ad); CCX_SYM_FREE(c->old_au);
    memset(c,0,sizeof(*c));
}
static int ccx_sym_cached(CCXSymmetricCSRCache *c,ITG n,ITG nz,
        const ITG *counts,const ITG *rows,const double *ad,const double *au,
        ITG **out_ptr,ITG **out_col,double **out_values,int *reuse) {
    size_t i,j,src=0,dst=0,total,bytes;
    int same=0;
    *reuse=0;
    if(sizeof(ITG)!=4 || n<=0 || nz<0 || !counts || !ad ||
       (nz && (!rows || !au)) || (uint64_t)n+(uint64_t)nz>=INT_MAX) {
        ccx_sym_clear(c);return 0;
    }
    total=(size_t)n+(size_t)nz;
    /* Outputs 12*total, snapshots 12*total, row pointer 4*(n+1).
     * Cap OPTIONAL retained memory; ordinary conversion remains available. */
    bytes=24*total+4*((size_t)n+1);
    if(bytes>3ULL*1024*1024*1024) {ccx_sym_clear(c);return 0;}
    same=c->ptr && c->n==n && c->nz==nz &&
        !memcmp(c->counts,counts,(size_t)n*sizeof(ITG)) &&
        (!nz || !memcmp(c->rows,rows,(size_t)nz*sizeof(ITG)));
    if(same) {
        if(!memcmp(c->old_ad,ad,(size_t)n*sizeof(double)) &&
           (!nz || !memcmp(c->old_au,au,(size_t)nz*sizeof(double)))) {
            *reuse=2;
        } else {
            for(i=0;i<(size_t)n;++i) {
                dst=(size_t)c->ptr[i]-1;
                memcpy(c->values+dst,ad+i,sizeof(double));
                if(counts[i]) memcpy(c->values+dst+1,au+src,(size_t)counts[i]*sizeof(double));
                src+=(size_t)counts[i];
            }
            memcpy(c->old_ad,ad,(size_t)n*sizeof(double));
            if(nz)memcpy(c->old_au,au,(size_t)nz*sizeof(double));
            *reuse=1;
        }
    } else {
        CCXSymmetricCSRCache next={0};
        ccx_sym_clear(c);
        /* Validate before allocating/committing. */
        for(i=0;i<(size_t)n;++i) {
            if(counts[i]<0 || (size_t)counts[i]>(size_t)nz-src)return 0;
            ITG prior=(ITG)i+1;
            for(j=0;j<(size_t)counts[i];++j) {
                ITG row=rows[src++];
                if(row<=prior || row>n)return 0;
                prior=row;
            }
        }
        if(src!=(size_t)nz)return 0;
        next.ptr=(ITG*)CCX_SYM_ALLOC(((size_t)n+1)*sizeof(ITG));
        next.col=(ITG*)CCX_SYM_ALLOC(total*sizeof(ITG));
        next.counts=(ITG*)CCX_SYM_ALLOC((size_t)n*sizeof(ITG));
        next.values=(double*)CCX_SYM_ALLOC(total*sizeof(double));
        next.old_ad=(double*)CCX_SYM_ALLOC((size_t)n*sizeof(double));
        if(nz) {
            next.rows=(ITG*)CCX_SYM_ALLOC((size_t)nz*sizeof(ITG));
            next.old_au=(double*)CCX_SYM_ALLOC((size_t)nz*sizeof(double));
        }
        if(!next.ptr || !next.col || !next.counts || !next.values || !next.old_ad ||
           (nz && (!next.rows || !next.old_au))) {ccx_sym_clear(&next);return 0;}
        src=0;dst=0;
        for(i=0;i<(size_t)n;++i) {
            next.ptr[i]=(ITG)dst+1;next.col[dst]=(ITG)i+1;
            memcpy(next.values+dst,ad+i,sizeof(double));++dst;
            if(counts[i]) {
                memcpy(next.col+dst,rows+src,(size_t)counts[i]*sizeof(ITG));
                memcpy(next.values+dst,au+src,(size_t)counts[i]*sizeof(double));
            }
            dst+=(size_t)counts[i];src+=(size_t)counts[i];
        }
        next.ptr[n]=(ITG)total+1;
        memcpy(next.counts,counts,(size_t)n*sizeof(ITG));
        memcpy(next.old_ad,ad,(size_t)n*sizeof(double));
        if(nz) {
            memcpy(next.rows,rows,(size_t)nz*sizeof(ITG));
            memcpy(next.old_au,au,(size_t)nz*sizeof(double));
        }
        next.n=n;next.nz=nz;*c=next;
    }
    *out_ptr=c->ptr;*out_col=c->col;*out_values=c->values;
    return 1;
}
#endif
