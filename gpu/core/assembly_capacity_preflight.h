#ifndef CCX_ASSEMBLY_CAPACITY_PREFLIGHT_H
#define CCX_ASSEMBLY_CAPACITY_PREFLIGHT_H
/* Proposed host-only guard, not installed into the solver.
 * Include after assembly_map.h. It does not construct or modify a matrix.
 * Return 1 only when the existing full-arena backend would necessarily reject
 * the same supported map due to its fixed capacity limit. All uncertain or
 * unsupported inputs return 0 and leave the existing validation path in charge.
 */
struct ccx_am_capacity_report {
 uint64_t references,device_bytes;
};
static inline int ccx_am_capacity_preflight(const struct ccx_am_input *a,
 uint64_t device_cap,struct ccx_am_capacity_report *report){
 uint32_t e,p=0,t=0,w;int previous=-1;uint64_t refs=0,slots,bytes;
 if(report){report->references=0;report->device_bytes=0;}
 if(!a||!report||sizeof(int)!=4||!a->ne||!a->nk||!a->count||!a->neq||!a->nthreads||
    !a->ids||!a->ipkon||!a->kon||!a->nactdof||!a->neapar||!a->nebpar)return 0;
 if(a->ne>(uint32_t)INT_MAX||a->nk>(uint32_t)INT_MAX||a->neq>(uint32_t)INT_MAX||
    a->nthreads>(uint32_t)INT_MAX||a->count>a->ne||a->nthreads>a->count||
    (uint64_t)a->count*CCX_AM_KE>UINT64_C(0x80000000)||
    (uint64_t)a->nk*4>SIZE_MAX/sizeof(int)||a->nkon>SIZE_MAX/sizeof(int))return 0;
 slots=(uint64_t)a->neq+a->nz;if(!slots||slots>=UINT32_MAX)return 0;
 /* If even all 465 references per element fit, preserve the existing path
  * without reading connectivity, DOFs, or building a new snapshot. */
 bytes=((uint64_t)a->count*557+slots)*sizeof(double)+
       ((uint64_t)a->count*3+slots+1+(uint64_t)a->count*CCX_AM_KE+1)*sizeof(uint32_t);
 if(bytes<=device_cap)return 0;
 for(w=0;w<a->nthreads;++w){
  int first=a->neapar[w],last=a->nebpar[w];
  if(first<0||last<first||(uint32_t)last>=a->ne||first<=previous)return 0;
  previous=last;
 }
 for(e=0;e<a->ne;++e){
  int offset=a->ipkon[e],j,k;uint32_t positive=0;
  if(offset<0)continue;
  while(t<a->nthreads&&e>(uint32_t)a->nebpar[t])++t;
  if(t==a->nthreads||e<(uint32_t)a->neapar[t]||p>=a->count||a->ids[p]!=(int)e+1)return 0;
  if((size_t)offset>a->nkon||a->nkon-(size_t)offset<10)return 0;
  for(j=0;j<10;++j){
   int node=a->kon[(size_t)offset+(size_t)j];
   if(node<1||(uint32_t)node>a->nk)return 0;
   for(k=1;k<=3;++k){
    int dof=a->nactdof[((size_t)node-1)*4+(size_t)k];
    if(dof<0&&dof%2!=0)return 0; /* Existing map rejects MPC expansion. */
    if(dof>0){if((uint32_t)dof>a->neq)return 0;++positive;}
   }
  }
  /* The existing walk retains every local pair with two positive DOFs,
   * including repeated global DOFs. Its DOUBLE flag does not change nref. */
  refs+=(uint64_t)positive*(positive+1)/2;
  if(refs>UINT32_MAX)return 0;
  ++p;
 }
 if(p!=a->count)return 0;
 /* Exact existing assembly_backend.cuh arena layout; includes unused au tail. */
 bytes=((uint64_t)a->count*557+slots)*sizeof(double)+
       ((uint64_t)a->count*3+slots+1+refs+1)*sizeof(uint32_t);
 report->references=refs;report->device_bytes=bytes;
 return bytes>device_cap;
}
#endif
