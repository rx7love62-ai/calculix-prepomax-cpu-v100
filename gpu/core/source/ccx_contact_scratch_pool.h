#ifndef CCX_CONTACT_SCRATCH_POOL_H
#define CCX_CONTACT_SCRATCH_POOL_H
#include <windows.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
/* The existing assembly routine is single-instance. Worker threads only use
 * leased arrays; the owner resets dirty support after joining every worker.
 * Neither numeric values nor previous contact state are reused. */
typedef struct {
 double *d,*u; unsigned char *dirty_d,*dirty_u;
 size_t nd,nu,bd,bu;int planes,registered;
} CCXContactScratch;
static CCXContactScratch ccx_contact_scratch;
static void ccx_contact_scratch_clear(void){
 CCXContactScratch *p=&ccx_contact_scratch;
 free(p->d);free(p->u);free(p->dirty_d);free(p->dirty_u);
 int registered=p->registered;memset(p,0,sizeof(*p));p->registered=registered;
}
static void ccx_contact_scratch_zero(double *a,size_t n,int planes,const unsigned char *dirty,int workers){
 size_t blocks=(n+CCX_CONTACT_TILE-1)/CCX_CONTACT_TILE;
 #pragma omp parallel for schedule(static) num_threads(workers)
 for(int w=0;w<planes;++w){
  double *v=a+(size_t)w*n;
  for(size_t b=0;b<blocks;++b)if(dirty[b]){
   size_t start=b*CCX_CONTACT_TILE,count=n-start;
   if(count>CCX_CONTACT_TILE)count=CCX_CONTACT_TILE;
   memset(v+start,0,count*sizeof(double));
  }
 }
}
static int ccx_contact_scratch_acquire(const CCXContactMask *m,size_t nd,size_t nu,
 int planes,int workers,double **d,double **u,int *reused){
 CCXContactScratch *p=&ccx_contact_scratch;
 const char *mode=getenv("CCX_CONTACT_SCRATCH_POOL");
 *reused=0;
 if(!mode||strcmp(mode,"1")||!m||!m->diagonal||!m->offdiagonal||planes<1||planes>32||
    workers<1||workers>32||nd>SIZE_MAX/sizeof(double)/(size_t)planes||
    nu>SIZE_MAX/sizeof(double)/(size_t)planes){ccx_contact_scratch_clear();return 0;}
 uint64_t cap=UINT64_C(8)*1024*1024*1024;
 const char *limit=getenv("CCX_CONTACT_SCRATCH_MAX_BYTES");
 if(limit&&*limit){char *end;errno=0;unsigned long long v=strtoull(limit,&end,10);
  if(errno||*end||!v||v>cap){ccx_contact_scratch_clear();return 0;}cap=(uint64_t)v;}
 if(m->nd!=(nd+CCX_CONTACT_TILE-1)/CCX_CONTACT_TILE||m->nu!=(nu+CCX_CONTACT_TILE-1)/CCX_CONTACT_TILE){ccx_contact_scratch_clear();return 0;}
 uint64_t max_count=cap/(sizeof(double)*(unsigned)planes);
 if((uint64_t)nd>max_count||(uint64_t)nu>max_count-(uint64_t)nd){ccx_contact_scratch_clear();return 0;}
 uint64_t requested=((uint64_t)nd+(uint64_t)nu)*sizeof(double)*(unsigned)planes;
 if(requested>cap){ccx_contact_scratch_clear();return 0;}
 if(p->d&&p->nd==nd&&p->nu==nu&&p->planes==planes&&p->bd==m->nd&&p->bu==m->nu){
  ccx_contact_scratch_zero(p->d,nd,planes,p->dirty_d,workers);
  ccx_contact_scratch_zero(p->u,nu,planes,p->dirty_u,workers);*reused=1;
 }else{
  ccx_contact_scratch_clear();MEMORYSTATUSEX status={0};status.dwLength=sizeof(status);
  if(!GlobalMemoryStatusEx(&status)||status.ullAvailPhys<requested+UINT64_C(2)*1024*1024*1024)return 0;
  p->d=(double*)calloc((size_t)planes*nd,sizeof(double));p->u=(double*)calloc((size_t)planes*nu,sizeof(double));
  p->dirty_d=(unsigned char*)calloc(m->nd?m->nd:1,1);p->dirty_u=(unsigned char*)calloc(m->nu?m->nu:1,1);
  if(!p->d||!p->u||!p->dirty_d||!p->dirty_u){ccx_contact_scratch_clear();return 0;}
  p->nd=nd;p->nu=nu;p->bd=m->nd;p->bu=m->nu;p->planes=planes;
  if(!p->registered){if(atexit(ccx_contact_scratch_clear)){ccx_contact_scratch_clear();return 0;}p->registered=1;}
 }
 memcpy(p->dirty_d,m->diagonal,m->nd);memcpy(p->dirty_u,m->offdiagonal,m->nu);
 *d=p->d;*u=p->u;return 1;
}
#endif
