#ifndef CCX_CONTACT_SPARSE_REDUCE_H
#define CCX_CONTACT_SPARSE_REDUCE_H
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <fenv.h>
/* A conservative support mask, rebuilt from CURRENT contact connectivity.
 * No geometric/contact-state cache is used. Every output retains worker order.
 * Untouched entries still receive +0 once, preserving signed-zero semantics
 * of the original repeated additions of calloc-initialized positive zeros. */
#define CCX_CONTACT_TILE 256u
typedef struct {
    unsigned char *diagonal, *offdiagonal;
    size_t nd, nu, marked_d, marked_u;
} CCXContactMask;
static void ccx_contact_mask_free(CCXContactMask *m) {
    free(m->diagonal); free(m->offdiagonal); memset(m,0,sizeof(*m));
}
static void ccx_contact_mark(unsigned char *bits,size_t first,size_t last) {
    if(first<last) memset(bits+first/CCX_CONTACT_TILE,1,
        (last-1)/CCX_CONTACT_TILE-first/CCX_CONTACT_TILE+1);
}
static int ccx_contact_mask_build(CCXContactMask *m,int nk,int ne,int ne0,
    const int *ipkon,const int *kon,const char *lakon,const int *nactdof,
    int stride,int neq,const int *jq,int lower_used,int upper_offset,int mortar) {
    unsigned char *seen=NULL;
    memset(m,0,sizeof(*m));
    if(nk<0||ne0<0||ne<ne0||neq<0||stride!=4||lower_used<0||
       upper_offset<lower_used||fegetround()!=FE_TONEAREST) return 0;
    const size_t total=(size_t)lower_used+(size_t)upper_offset;
    m->nd=((size_t)neq+CCX_CONTACT_TILE-1)/CCX_CONTACT_TILE;
    m->nu=(total+CCX_CONTACT_TILE-1)/CCX_CONTACT_TILE;
    m->diagonal=calloc(m->nd?m->nd:1,1);
    m->offdiagonal=calloc(m->nu?m->nu:1,1);
    if(!m->diagonal||!m->offdiagonal) goto reject;
    if(jq[0]!=1||jq[neq]<1||jq[neq]-1>lower_used) goto reject;
    for(int d=0;d<neq;++d)
        if(jq[d]<1||jq[d+1]<jq[d]||jq[d+1]-1>lower_used) goto reject;
    /* Connectivity and DOF arrays are immutable during this call. A node's
     * three columns therefore need marking only once, even when thousands of
     * contact springs share it. Keep checking every connectivity entry before
     * indexing seen, so invalid duplicate/tail IDs cannot escape validation.
     * This scratch is rebuilt for each contact state; no cache can go stale. */
    seen=calloc(nk?(size_t)nk:1,1);
    if(!seen) goto reject;
    for(int e=ne0;e<ne;++e) {
        if(ipkon[e]<0) continue;
        const char *tag=lakon+(size_t)e*8;
        if(tag[0]!='E'||tag[1]!='S'||tag[6]!='C'||ipkon[e]<1) goto reject;
        if(tag[7]<'0'||tag[7]>'9') goto reject;
        int nodes=mortar==1?kon[ipkon[e]-1]:tag[7]-'0'+1;
        if(nodes<1||nodes>20) goto reject;
        for(int j=0;j<nodes;++j) {
            int node=kon[ipkon[e]+j];
            if(node<1||node>nk) goto reject;
            if(seen[node-1]) continue;
            seen[node-1]=1;
            for(int k=1;k<=3;++k) {
                int dof=nactdof[(size_t)(node-1)*stride+k];
                if(dof<=0) continue; /* MPC excluded by caller. SPC adds nothing. */
                if(dof>neq) goto reject;
                size_t d=(size_t)dof-1,first=(size_t)jq[d]-1,last=(size_t)jq[d+1]-1;
                ccx_contact_mark(m->diagonal,d,d+1);
                ccx_contact_mark(m->offdiagonal,first,last);
                ccx_contact_mark(m->offdiagonal,first+upper_offset,last+upper_offset);
            }
        }
    }
    for(size_t b=0;b<m->nd;++b) m->marked_d+=m->diagonal[b]!=0;
    for(size_t b=0;b<m->nu;++b) m->marked_u+=m->offdiagonal[b]!=0;
    free(seen);
    return 1;
reject:
    free(seen);
    ccx_contact_mask_free(m); return 0;
}
static void ccx_contact_reduce(double *restrict dst,const double *restrict src,
    size_t count,int planes,int workers,const unsigned char *mask) {
    const size_t blocks=(count+CCX_CONTACT_TILE-1)/CCX_CONTACT_TILE;
    #pragma omp parallel for schedule(static) num_threads(workers)
    for(size_t b=0;b<blocks;++b) {
        size_t start=b*CCX_CONTACT_TILE,end=start+CCX_CONTACT_TILE;
        if(end>count) end=count;
        if(!mask[b]) {
            #pragma omp simd
            for(size_t i=start;i<end;++i) dst[i]=dst[i]+0.0;
        } else {
            for(int j=0;j<planes;++j) {
                const double *p=src+(size_t)j*count;
                #pragma omp simd
                for(size_t i=start;i<end;++i) dst[i]=dst[i]+p[i];
            }
        }
    }
}
/* Audit helper: all omitted source bytes must be positive zero, not merely
 * numerically zero. It is enabled in verification/benchmark, not production. */
static int ccx_contact_mask_source_valid(const double *src,size_t count,
    int planes,const unsigned char *mask) {
    for(int j=0;j<planes;++j) for(size_t i=0;i<count;++i) if(!mask[i/CCX_CONTACT_TILE]) {
        uint64_t bits; memcpy(&bits,src+(size_t)j*count+i,sizeof(bits));
        if(bits!=0) return 0;
    }
    return 1;
}
#endif
