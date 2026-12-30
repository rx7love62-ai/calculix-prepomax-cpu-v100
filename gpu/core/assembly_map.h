#ifndef CCX_ASSEMBLY_MAP_H
#define CCX_ASSEMBLY_MAP_H
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#define CCX_AM_DOUBLE UINT32_C(0x80000000)
#define CCX_AM_INDEX UINT32_C(0x7fffffff)
#define CCX_AM_KE 465u
enum ccx_am_status {
 CCX_AM_OK=0,CCX_AM_BAD_INPUT=1,CCX_AM_BOUNDS=2,CCX_AM_MPC=3,
 CCX_AM_PATTERN=4,CCX_AM_TOO_LARGE=5,CCX_AM_NO_MEMORY=6,CCX_AM_COVERAGE=7
};
typedef void *(*ccx_am_alloc_fn)(void *,size_t);
typedef void (*ccx_am_free_fn)(void *,void *);
struct ccx_am_allocator {void *ctx;ccx_am_alloc_fn alloc;ccx_am_free_fn free;};
struct ccx_am_input {
 /* ne is the symmetric pass limit. ids[count] must cover every active
    element in ascending 1-based order. ipkon[ne] contains kon[nkon] offsets.
    nactdof[4*nk] uses components 1..3. jq[neq+1] is 1-based lower CSC;
    irow[jq[neq]-1] is its used prefix. nz includes unused au tail.
    neapar/nebpar[nthreads] are 0-based inclusive worker ranges.
    All input arrays must remain immutable throughout both build walks. */
 uint32_t ne,nk,count,neq,nz,nthreads;
 size_t nkon;
 const int *ids,*ipkon,*kon,*nactdof,*jq,*irow,*neapar,*nebpar;
};
struct ccx_am_map {
 uint32_t nslots,nref,count,nthreads;
 uint32_t *ptr,*ref,*owner;
 uint64_t allocated_bytes;
 struct ccx_am_allocator allocator;
};
static inline void *ccx_am_malloc_default(void *ctx,size_t n){(void)ctx;return malloc(n);}
static inline void ccx_am_free_default(void *ctx,void *p){(void)ctx;free(p);}
static inline void ccx_am_destroy(struct ccx_am_map *m){
 if(!m)return;
 if(m->allocator.free){
  if(m->ptr)m->allocator.free(m->allocator.ctx,m->ptr);
  if(m->ref)m->allocator.free(m->allocator.ctx,m->ref);
  if(m->owner)m->allocator.free(m->allocator.ctx,m->owner);
 }
 memset(m,0,sizeof(*m));
}
static inline int ccx_am_validate(const struct ccx_am_input *a,uint32_t *nslots){
 uint64_t ns;uint32_t c,t,used;int previous=-1;
 if(!a||!nslots||!a->ne||!a->nk||!a->count||!a->neq||!a->nthreads||
    !a->ids||!a->ipkon||!a->kon||!a->nactdof||!a->jq||!a->neapar||!a->nebpar)
  return CCX_AM_BAD_INPUT;
 if(sizeof(int)!=4)return CCX_AM_BAD_INPUT;
 if(a->ne>(uint32_t)INT_MAX||a->nk>(uint32_t)INT_MAX||a->neq>(uint32_t)INT_MAX||
    a->nthreads>(uint32_t)INT_MAX||(uint64_t)a->count*CCX_AM_KE>UINT64_C(0x80000000))
  return CCX_AM_TOO_LARGE;
 if(a->count>a->ne||a->nthreads>a->count)return CCX_AM_COVERAGE;
 ns=(uint64_t)a->neq+a->nz;
 if(ns>=UINT32_MAX||((uint64_t)a->neq+1)>SIZE_MAX/sizeof(int)||(uint64_t)a->nk*4>SIZE_MAX/sizeof(int)||
    (uint64_t)a->ne>SIZE_MAX/sizeof(int)||a->nkon>SIZE_MAX/sizeof(int))
  return CCX_AM_TOO_LARGE;
 if(a->jq[0]!=1||a->jq[a->neq]<1)return CCX_AM_PATTERN;
 used=(uint32_t)a->jq[a->neq]-1;
 if(used>a->nz||(uint64_t)used>SIZE_MAX/sizeof(int)||(used&&!a->irow))return CCX_AM_PATTERN;
 for(c=0;c<a->neq;++c){
  int first=a->jq[c],last=a->jq[c+1],row_previous=(int)c+1;uint32_t q;
  if(first<1||last<first||(uint32_t)(last-1)>used)return CCX_AM_PATTERN;
  for(q=(uint32_t)first-1;q<(uint32_t)last-1;++q){
   int row=a->irow[q];if(row<=row_previous||row>(int)a->neq)return CCX_AM_PATTERN;
   row_previous=row;
  }
 }
 for(t=0;t<a->nthreads;++t){
  int first=a->neapar[t],last=a->nebpar[t];
  if(first<0||last<first||(uint32_t)last>=a->ne||first<=previous)return CCX_AM_COVERAGE;
  previous=last;
 }
 *nslots=(uint32_t)ns;return CCX_AM_OK;
}
static inline int ccx_am_slot(const struct ccx_am_input *a,int d1,int d2,uint32_t *slot){
 uint32_t lo,hi,end;int col,row;
 if(d1==d2){*slot=(uint32_t)d1-1;return CCX_AM_OK;}
 col=d1<d2?d1:d2;row=d1<d2?d2:d1;
 lo=(uint32_t)a->jq[col-1]-1;hi=(uint32_t)a->jq[col]-1;end=hi;
 while(lo<hi){uint32_t mid=lo+(hi-lo)/2;if(a->irow[mid]<row)lo=mid+1;else hi=mid;}
 if(lo==end||a->irow[lo]!=row)return CCX_AM_PATTERN;
 *slot=a->neq+lo;return CCX_AM_OK;
}
static inline int ccx_am_walk_cached(const struct ccx_am_input *a,struct ccx_am_map *m,int fill,uint32_t *scratch){
 uint32_t e,p=0,t=0;uint64_t total=0;
 if(fill&&scratch){
  /* Source order remains element -> jj -> ll, not packed Ke order. */
  for(p=0;p<a->count;++p){
   int j,l;
   for(j=0;j<30;++j)for(l=j;l<30;++l){
    uint32_t source=p*CCX_AM_KE+(uint32_t)(l*(l+1)/2+j);
    uint32_t code=scratch[source],slot,destination;
    if(code==UINT32_MAX)continue;
    slot=code&CCX_AM_INDEX;if(slot>=m->nslots)return CCX_AM_PATTERN;
    destination=m->ptr[slot]++;
    if(destination>=m->nref)return CCX_AM_COVERAGE;
    m->ref[destination]=source|(code&CCX_AM_DOUBLE);++total;
   }
  }
  return total==m->nref?CCX_AM_OK:CCX_AM_COVERAGE;
 }
 for(e=0;e<a->ne;++e){
  int d[30],j,l,offset=a->ipkon[e];
  if(offset<0)continue;
  while(t<a->nthreads&&e>(uint32_t)a->nebpar[t])++t;
  if(t==a->nthreads||e<(uint32_t)a->neapar[t]||p>=a->count||a->ids[p]!=(int)e+1)return CCX_AM_COVERAGE;
  if((size_t)offset>a->nkon||a->nkon-(size_t)offset<10)return CCX_AM_BOUNDS;
  if(!fill)m->owner[p]=t;else if(m->owner[p]!=t)return CCX_AM_COVERAGE;
  for(j=0;j<10;++j){
   int node=a->kon[(size_t)offset+(size_t)j],k;
   if(node<1||(uint32_t)node>a->nk)return CCX_AM_BOUNDS;
   for(k=0;k<3;++k){
    int dof=a->nactdof[((size_t)node-1)*4+(size_t)k+1];
    if(dof<0&&dof%2!=0)return CCX_AM_MPC;
    if(dof>0&&(uint32_t)dof>a->neq)return CCX_AM_BOUNDS;
    d[3*j+k]=dof;
   }
  }
  for(j=0;j<30;++j)for(l=j;l<30;++l){
   uint32_t slot,r=p*CCX_AM_KE+(uint32_t)(l*(l+1)/2+j);int status;
   uint32_t doubled=(d[j]==d[l]&&j!=l)?CCX_AM_DOUBLE:0;
   if(scratch)scratch[r]=UINT32_MAX;
   if(d[j]<=0||d[l]<=0)continue;
   status=ccx_am_slot(a,d[j],d[l],&slot);if(status)return status;
   if(scratch)scratch[r]=slot|doubled;
   if(total==UINT32_MAX)return CCX_AM_TOO_LARGE;
   ++total;
   if(!fill){
    if(m->ptr[slot+1]==UINT32_MAX)return CCX_AM_TOO_LARGE;
    ++m->ptr[slot+1];
   }else{
    uint32_t destination=m->ptr[slot]++;
    if(destination>=m->nref)return CCX_AM_COVERAGE;
    m->ref[destination]=r|doubled;
   }
  }
  ++p;
 }
 if(p!=a->count)return CCX_AM_COVERAGE;
 if(fill){if(total!=m->nref)return CCX_AM_COVERAGE;}else m->nref=(uint32_t)total;
 return CCX_AM_OK;
}
/* out must be zero-initialized/destroyed. No extra cursor allocation;
   ptr becomes a cursor during the second stable walk, then is restored. */
static inline int ccx_am_build_impl(const struct ccx_am_input *a,
 const struct ccx_am_allocator *allocator,uint64_t max_bytes,struct ccx_am_map *out,int cache_slots){
 struct ccx_am_map m;uint64_t ptrbytes,ownerbytes,refbytes,scratchbytes=0,sum;uint32_t s,*scratch=NULL;int status;
 if(!out||out->ptr||out->ref||out->owner)return CCX_AM_BAD_INPUT;
 memset(&m,0,sizeof(m));
 if(allocator){
  if(!allocator->alloc||!allocator->free)return CCX_AM_BAD_INPUT;
  m.allocator=*allocator;
 }else{m.allocator.ctx=NULL;m.allocator.alloc=ccx_am_malloc_default;m.allocator.free=ccx_am_free_default;}
 status=ccx_am_validate(a,&m.nslots);if(status)return status;
 m.count=a->count;m.nthreads=a->nthreads;
 ptrbytes=((uint64_t)m.nslots+1)*sizeof(uint32_t);ownerbytes=(uint64_t)m.count*sizeof(uint32_t);
 if(cache_slots){
  if(m.nslots>=CCX_AM_DOUBLE)return CCX_AM_TOO_LARGE;
  scratchbytes=(uint64_t)m.count*CCX_AM_KE*sizeof(uint32_t);
 }
 if(ptrbytes>SIZE_MAX||ownerbytes>SIZE_MAX||scratchbytes>SIZE_MAX||ptrbytes+ownerbytes+scratchbytes>max_bytes)return CCX_AM_TOO_LARGE;
 m.ptr=(uint32_t *)m.allocator.alloc(m.allocator.ctx,(size_t)ptrbytes);
 if(!m.ptr){status=CCX_AM_NO_MEMORY;goto fail;}
 memset(m.ptr,0,(size_t)ptrbytes);
 m.owner=(uint32_t *)m.allocator.alloc(m.allocator.ctx,(size_t)ownerbytes);
 if(!m.owner){status=CCX_AM_NO_MEMORY;goto fail;}
 if(cache_slots){
  scratch=(uint32_t *)m.allocator.alloc(m.allocator.ctx,(size_t)scratchbytes);
  if(!scratch){status=CCX_AM_NO_MEMORY;goto fail;}
 }
 status=ccx_am_walk_cached(a,&m,0,scratch);if(status)goto fail;
 refbytes=(uint64_t)m.nref*sizeof(uint32_t);
 if(refbytes>SIZE_MAX||ptrbytes+ownerbytes+refbytes+scratchbytes>max_bytes){status=CCX_AM_TOO_LARGE;goto fail;}
 sum=0;
 for(s=0;s<m.nslots;++s){sum+=m.ptr[s+1];if(sum>UINT32_MAX){status=CCX_AM_TOO_LARGE;goto fail;}m.ptr[s+1]=(uint32_t)sum;}
 if(sum!=m.nref){status=CCX_AM_COVERAGE;goto fail;}
 if(m.nref){m.ref=(uint32_t *)m.allocator.alloc(m.allocator.ctx,(size_t)refbytes);if(!m.ref){status=CCX_AM_NO_MEMORY;goto fail;}}
 status=ccx_am_walk_cached(a,&m,1,scratch);if(status)goto fail;
 for(s=m.nslots;s>0;--s)m.ptr[s]=m.ptr[s-1];
 m.ptr[0]=0;
 if(m.ptr[m.nslots]!=m.nref){status=CCX_AM_COVERAGE;goto fail;}
 if(scratch){m.allocator.free(m.allocator.ctx,scratch);scratch=NULL;}
 m.allocated_bytes=ptrbytes+ownerbytes+refbytes;*out=m;return CCX_AM_OK;
fail:
 if(scratch)m.allocator.free(m.allocator.ctx,scratch);
 ccx_am_destroy(&m);return status;
}
static inline int ccx_am_build_uncached(const struct ccx_am_input *a,
 const struct ccx_am_allocator *allocator,uint64_t max_bytes,struct ccx_am_map *out){
 return ccx_am_build_impl(a,allocator,max_bytes,out,0);
}
static inline int ccx_am_build(const struct ccx_am_input *a,
 const struct ccx_am_allocator *allocator,uint64_t max_bytes,struct ccx_am_map *out){
 int cache_slots=0;
 if(a){
  uint64_t slots=(uint64_t)a->neq+a->nz,entries=(uint64_t)a->count*CCX_AM_KE;
  uint64_t scratchbytes=entries*sizeof(uint32_t),base=(slots+1+(uint64_t)a->count)*sizeof(uint32_t);
  if(slots<CCX_AM_DOUBLE&&entries<=CCX_AM_DOUBLE&&scratchbytes<=SIZE_MAX&&base+2*scratchbytes<=max_bytes)
   cache_slots=1;
 }
 return ccx_am_build_impl(a,allocator,max_bytes,out,cache_slots);
}
#endif
