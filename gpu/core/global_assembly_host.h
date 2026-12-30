/* Included after b/read_mode/load_bridge in ccx_element_host.c. */
#include "assembly_map.h"
#include "exact_snapshot.h"
#include "assembly_capacity_preflight.h"
#include "bulk_contact_scope.h"
#include "bulk_map_key.h"
typedef int (__cdecl *assembly_fn)(int,const double*,const double*,const double*,
 const double*,const double*,const int*,int*,int,int,int,const uint32_t*,
 const uint32_t*,const uint32_t*,uint64_t,uint64_t,int,double*,double*);
static struct {
 struct ccx_am_map map;struct ccx_snapshot key;uint64_t revision;
 assembly_fn bridge;
} global_assembly;
static void release_global_device_if_unused(void){
 if(global_assembly.bridge&&!b.global_ready){
  typedef int (__cdecl *release_fn)(void);
  release_fn f=(release_fn)GetProcAddress(module,"ccx_elements_assembly_release_v1");
  if(!f||f())fail("cannot release unused global GPU assembly memory");
 }
}
static int try_global_assembly(const struct ccx_element_inputs *a,const double *co,
 const double *u,const double *stress,const double *young,const double *poisson){
 const struct ccx_assembly_inputs *g=a->assembly;
 const char *setting=getenv("CCX_GPU_ASSEMBLY"),*reuse=getenv("CCX_ASSEMBLY_REUSE");
 struct ccx_am_input in;struct ccx_bulk_map_key key;
 uint64_t device_cap=UINT64_C(2)*1024*1024*1024,host_map_cap=UINT64_C(1073741824);
 int phase_release=0,map_on_gpu=0,tiled_capacity=0;
 size_t nkon=0;int e,active=0,used,rebuilt=0,result,allow_reuse=1,bulk_contact=0;
 double start=seconds();
 if(!setting||!*setting||!strcmp(setting,"off"))return 0;
 if(strcmp(setting,"on"))fail("CCX_GPU_ASSEMBLY must be off or on");
 if(!g||b.mode!=2)return 0;
 if(GetEnvironmentVariableW(L"CCX_BULK_ASSEMBLY_CAPTURE",NULL,0))return 0;
 {
  const char *extension=getenv("CCX_GPU_BULK_CONTACT");
  if(extension&&strcmp(extension,"on")&&strcmp(extension,"off"))
   fail("CCX_GPU_BULK_CONTACT must be off or on");
  bulk_contact=extension&&!strcmp(extension,"on");
 }
 {
  typedef int (__cdecl *limits_fn)(uint64_t*,uint64_t*,int*);
  limits_fn limits=(limits_fn)GetProcAddress(module,"ccx_elements_assembly_limits_v2");
  if(limits&&limits(&device_cap,&host_map_cap,&phase_release)){
   fprintf(stderr,"[CCX-global-assembly] fallback=invalid_memory_policy\n");return 0;
  }
  if(!device_cap||device_cap>UINT64_C(6)*1024*1024*1024||
     !host_map_cap||host_map_cap>UINT64_C(2)*1024*1024*1024||
     (phase_release!=0&&phase_release!=1)){
   fprintf(stderr,"[CCX-global-assembly] fallback=invalid_memory_limits\n");return 0;
  }
 }
 {
  typedef int (__cdecl *tiled_cap_fn)(void);
  tiled_cap_fn cap=(tiled_cap_fn)GetProcAddress(module,"ccx_elements_assembly_tiled_capability_v1");
  tiled_capacity=cap&&cap()==1;
 }
 if(a->ithermal!=0||g->nload!=0||!ccx_bulk_contact_scope(a,g,bulk_contact)||
    g->element_limit<1||g->element_limit>b.bulk||g->neq<=0||g->nz<0||
    g->threads<1||!g->nactdof||!g->jq||!g->nea||!g->neb||!g->ad||
    (g->nz&&!g->au)||GetEnvironmentVariableW(L"CCX_ELEMENT_CAPTURE_DIR",NULL,0)){
  fprintf(stderr,"[CCX-global-assembly] fallback=scope_guard thermal=%d loads=%d nasym=%d\n",a->ithermal,g->nload,g->nasym);
  return 0;
 }
 if(b.invalid||b.count!=b.eligible)return 0;
 for(e=0;e<g->element_limit;++e)if(a->ipkon[e]>=0){
  size_t end=(size_t)a->ipkon[e]+10;
  ++active;if(!element_guard(a,e))return 0;
  if(end>nkon)nkon=end;
 }
 if(active!=b.count)return 0;
 if(g->jq[g->neq]<1||(used=g->jq[g->neq]-1)>g->nz)return 0;
 /* Only ccx_am_input (bulk mapping inputs) enters the integer-map key.
  * The contact scope above is rechecked every call; tail creation/removal
  * cannot invalidate a map whose full CSC/DOF/bulk/worker inputs are exact. */
 /* Material assignments/geometry are revalidated and packed every call.
    They affect numeric Ke, not scatter positions, and are compared in DLL. */
 /* Skip a host map only when the unchanged full-arena GPU backend would
    necessarily reject it for capacity. Uncertain inputs use the old path. */
 memset(&in,0,sizeof(in));
 in.ne=g->element_limit;in.nk=a->nk;in.count=b.count;in.neq=g->neq;in.nz=g->nz;
 in.nthreads=g->threads;in.nkon=nkon;in.ids=b.ids;in.ipkon=a->ipkon;in.kon=a->kon;
 in.nactdof=g->nactdof;in.jq=g->jq;in.irow=g->irow;in.neapar=g->nea;in.nebpar=g->neb;
 ccx_bulk_map_key_init(&key,&in,a->lakon);
 {
  struct ccx_am_capacity_report capacity;
  if(!tiled_capacity&&ccx_am_capacity_preflight(&in,device_cap,&capacity)){
   ccx_am_destroy(&global_assembly.map);ccx_snapshot_clear(&global_assembly.key);
   fprintf(stderr,"[CCX-global-assembly] fallback=device_capacity_preflight elements=%d estimated_refs=%llu estimated_device_bytes=%llu cap_bytes=%llu\n",
    b.count,(unsigned long long)capacity.references,(unsigned long long)capacity.device_bytes,(unsigned long long)device_cap);
   return 0;
  }
 }
 if(!ccx_snapshot_equal(&global_assembly.key,key.part,CCX_BULK_MAP_KEY_PARTS)){
  ccx_am_destroy(&global_assembly.map);ccx_snapshot_clear(&global_assembly.key);
  memset(&in,0,sizeof(in));
  in.ne=g->element_limit;in.nk=a->nk;in.count=b.count;in.neq=g->neq;in.nz=g->nz;
  in.nthreads=g->threads;in.nkon=nkon;in.ids=b.ids;in.ipkon=a->ipkon;in.kon=a->kon;
  in.nactdof=g->nactdof;in.jq=g->jq;in.irow=g->irow;in.neapar=g->nea;in.nebpar=g->neb;
  {
   const char *map_setting=getenv("CCX_GPU_ASSEMBLY_MAP");
   if(map_setting&&strcmp(map_setting,"on")&&strcmp(map_setting,"off"))
    fail("CCX_GPU_ASSEMBLY_MAP must be off or on");
   result=CCX_AM_BAD_INPUT;
   if(map_setting&&!strcmp(map_setting,"on")){
    typedef int (__cdecl *map_fn)(const struct ccx_am_input*,
     const struct ccx_am_allocator*,uint64_t,struct ccx_am_map*);
    map_fn make_map=(map_fn)GetProcAddress(module,"ccx_elements_build_map_v1");
    if(make_map){
     struct ccx_am_allocator allocator={NULL,ccx_am_malloc_default,ccx_am_free_default};
     {CCX_PROFILE_SCOPE("gpu_assembly_map");
      result=make_map(&in,&allocator,host_map_cap,&global_assembly.map);}
     if(result<0)fail("GPU assembly map failed");
     if(!result)map_on_gpu=1;
     else fprintf(stderr,"[CCX-global-assembly] gpu_map_fallback=%d\n",result);
    }
   }
   if(!map_on_gpu)result=ccx_am_build(&in,NULL,host_map_cap,&global_assembly.map);
  }
  if(result||!ccx_snapshot_set(&global_assembly.key,key.part,CCX_BULK_MAP_KEY_PARTS,(size_t)1073741824)){
   ccx_am_destroy(&global_assembly.map);ccx_snapshot_clear(&global_assembly.key);
   fprintf(stderr,"[CCX-global-assembly] fallback=mapping_or_memory status=%d\n",result);
   return 0;
  }
  ++global_assembly.revision;if(!global_assembly.revision)fail("assembly revision overflow");
  rebuilt=1;
 }
 if(!global_assembly.bridge){
  global_assembly.bridge=(assembly_fn)GetProcAddress(module,"ccx_elements_assemble_v1");
  if(!global_assembly.bridge)fail("DLL does not export requested ccx_elements_assemble_v1");
 }
 if(reuse&&strcmp(reuse,"1")&&strcmp(reuse,"0"))fail("CCX_ASSEMBLY_REUSE must be 0 or 1");
 if(reuse&&!strcmp(reuse,"0"))allow_reuse=0;
 for(e=0;e<b.count;++e)if(b.nlgeom[e])allow_reuse=0;
 {CCX_PROFILE_SCOPE("gpu_global_assembly");
 result=global_assembly.bridge(b.count,co,u,stress,young,poisson,b.nlgeom,b.status,
  g->neq,g->nz,g->threads,global_assembly.map.ptr,global_assembly.map.ref,
  global_assembly.map.owner,global_assembly.map.nref,global_assembly.revision,
  allow_reuse,g->ad,g->au);}
 fprintf(stderr,"[CCX-global-assembly] mapping=%s revision=%llu elements=%d slots=%u refs=%u bytes=%llu elapsed_seconds=%.9f result=%d device_cap=%llu host_map_cap=%llu phase_release=%d map_builder=%s pass=%s total_elements=%d bulk_limit=%d\n",
  rebuilt?"built":"exact_reused",(unsigned long long)global_assembly.revision,b.count,
  global_assembly.map.nslots,global_assembly.map.nref,
  (unsigned long long)global_assembly.map.allocated_bytes,seconds()-start,result,
  (unsigned long long)device_cap,(unsigned long long)host_map_cap,phase_release,
  rebuilt?(map_on_gpu?"gpu":"cpu"):"exact_reused",g->nasym?"bulk_before_asymmetric_contact":"whole_symmetric",a->ne,g->element_limit);
 if(result<0)fail("GPU global assembly failed");
 if(result)return 0;
 for(e=0;e<b.count;++e)if(b.status[e])fail("successful GPU assembly returned bad element status");
 return 1;
}
