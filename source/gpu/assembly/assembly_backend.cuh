#ifndef CCX_GPU_ASSEMBLY_BACKEND_CUH
#define CCX_GPU_ASSEMBLY_BACKEND_CUH
#include <stdint.h>
#include <vector>
#include <new>
#include <limits>
#include "assembly_memory_policy.h"
namespace {
static_assert(sizeof(int)==4,"assembly ABI requires int32");
struct AssemblyKey {
 int ne=0,neq=0,nz=0,threads=0;uint64_t nref=0,revision=0;
 bool same(const AssemblyKey &b)const{return ne==b.ne&&neq==b.neq&&nz==b.nz&&threads==b.threads&&nref==b.nref&&revision==b.revision;}
};
struct AssemblyPart{const void *data;size_t bytes;};
struct AssemblyHostCache{
 bool valid=false;AssemblyKey key;std::vector<unsigned char> input;std::vector<double> output;
 bool matches(const AssemblyKey &k,const AssemblyPart *part)const{
  if(!valid||!key.same(k))return false;
  size_t offset=0;
  for(int i=0;i<6;++i){
   if(offset>input.size()||part[i].bytes>input.size()-offset||
      memcmp(input.data()+offset,part[i].data,part[i].bytes))return false;
   offset+=part[i].bytes;
  }
  return offset==input.size();
 }
};
struct AssemblyDevice{
 unsigned char *arena=nullptr;size_t bytes=0;
 unsigned char *map_arena=nullptr;size_t map_bytes=0;
 bool separate_map=false;
 std::vector<unsigned char> map_snapshot;
 double *x=nullptr,*u=nullptr,*s=nullptr,*e=nullptr,*nu=nullptr,*ke=nullptr,*out=nullptr;
 int *nl=nullptr,*status=nullptr,*bad=nullptr;uint32_t *owner=nullptr,*ptr=nullptr,*refs=nullptr;
 cudaEvent_t start=nullptr,stop=nullptr;bool device_checked=false,map_valid=false;
 AssemblyKey map_key;
 void guard_device(){
  checked(cudaSetDevice(0),"assembly set V100 device");
  if(device_checked)return;
  cudaDeviceProp p{};checked(cudaGetDeviceProperties(&p,0),"assembly get device");
  if(p.major!=7||p.minor!=0||!strstr(p.name,"V100"))throw std::runtime_error("Assembly requires V100 as CUDA device zero");
  device_checked=true;
 }
 size_t allocated_bytes()const{return bytes+map_bytes;}
 bool exact_map(const AssemblyKey& key,size_t slots,const uint32_t* input_ptr,
                const uint32_t* input_refs,const uint32_t* input_owner)const{
  if(!map_valid||!map_key.same(key)||!separate_map)return false;
  const size_t pbytes=(slots+1)*sizeof(uint32_t),rbytes=size_t(key.nref)*sizeof(uint32_t),
               obytes=size_t(key.ne)*sizeof(uint32_t);
  return map_snapshot.size()==pbytes+rbytes+obytes&&
   !memcmp(map_snapshot.data(),input_ptr,pbytes)&&
   (!rbytes||!memcmp(map_snapshot.data()+pbytes,input_refs,rbytes))&&
   !memcmp(map_snapshot.data()+pbytes+rbytes,input_owner,obytes);
 }
 void remember_map(const AssemblyKey& key,size_t slots,const uint32_t* input_ptr,
                   const uint32_t* input_refs,const uint32_t* input_owner){
  const size_t pbytes=(slots+1)*sizeof(uint32_t),rbytes=size_t(key.nref)*sizeof(uint32_t),
               obytes=size_t(key.ne)*sizeof(uint32_t);
  map_snapshot.resize(pbytes+rbytes+obytes);
  memcpy(map_snapshot.data(),input_ptr,pbytes);
  if(rbytes)memcpy(map_snapshot.data()+pbytes,input_refs,rbytes);
  memcpy(map_snapshot.data()+pbytes+rbytes,input_owner,obytes);
 }
 bool ensure(size_t requested,const struct ccx_assembly_memory_policy &policy,
             bool retain_map,size_t requested_map){
  const uint64_t cap=policy.device_cap,reserve=policy.device_reserve;
  if(!requested||static_cast<uint64_t>(requested)>cap)return false;
  const size_t desired_map=retain_map?requested_map:0,desired_work=requested-desired_map;
  if(arena&&bytes==desired_work&&map_bytes==desired_map&&separate_map==retain_map)return true;
  size_t free_bytes=0,total_bytes=0;
  checked(cudaMemGetInfo(&free_bytes,&total_bytes),"assembly free memory");
  if(static_cast<uint64_t>(free_bytes)+allocated_bytes()<static_cast<uint64_t>(requested)+reserve)return false;
  if(separate_map!=retain_map||map_bytes!=desired_map){
   map_valid=false;std::vector<unsigned char>().swap(map_snapshot);
   if(map_arena){checked(cudaFree(map_arena),"assembly map resize free");map_arena=nullptr;map_bytes=0;}
  }
  if(arena&&(bytes!=desired_work||separate_map!=retain_map)){
   checked(cudaFree(arena),"assembly resize free");arena=nullptr;bytes=0;
   if(!separate_map)map_valid=false;
  }
  separate_map=retain_map;
  if(desired_map&&!map_arena){
   void* p=nullptr;checked(cudaMalloc(&p,desired_map),"assembly allocate retained map");
   map_arena=static_cast<unsigned char*>(p);map_bytes=desired_map;map_valid=false;
  }
  if(!arena){void *p=nullptr;checked(cudaMalloc(&p,desired_work),"assembly allocate workspace");
   arena=static_cast<unsigned char*>(p);bytes=desired_work;}
  return true;
 }
 void bind(int ne,size_t slots,uint64_t nref){
  double *d=reinterpret_cast<double*>(arena);
  x=d;d+=static_cast<size_t>(ne)*30;u=d;d+=static_cast<size_t>(ne)*30;
  s=d;d+=static_cast<size_t>(ne)*24;e=d;d+=static_cast<size_t>(ne)*4;nu=d;d+=static_cast<size_t>(ne)*4;
  ke=d;d+=static_cast<size_t>(ne)*465;out=d;d+=slots;
  uint32_t *q=reinterpret_cast<uint32_t*>(d);
  nl=reinterpret_cast<int*>(q);q+=ne;status=reinterpret_cast<int*>(q);q+=ne;
  if(separate_map){
   bad=reinterpret_cast<int*>(q);q=reinterpret_cast<uint32_t*>(map_arena);
   owner=q;q+=ne;ptr=q;q+=slots+1;refs=q;
  }else{
   owner=q;q+=ne;ptr=q;q+=slots+1;refs=q;q+=static_cast<size_t>(nref);bad=reinterpret_cast<int*>(q);
  }
 }
 void ensure_events(){
  if(!start)checked(cudaEventCreate(&start),"assembly create timer start");
  if(!stop)checked(cudaEventCreate(&stop),"assembly create timer stop");
 }
};
AssemblyDevice assembly_device;AssemblyHostCache assembly_host_cache;
/* Successful large-mode release leaves only the independent CPU cache alive.
 * All kernel/status/result transfers on the default stream have completed. */
int assembly_release_device() noexcept{
 assembly_device.map_valid=false;
 if(assembly_device.arena){
  cudaError_t err=cudaFree(assembly_device.arena);
  if(err!=cudaSuccess){
   fprintf(stderr,"[CCX-elements] FATAL assembly release: %s\n",cudaGetErrorString(err));return -2;
  }
  assembly_device.arena=nullptr;assembly_device.bytes=0;
 }
 if(assembly_device.map_arena){
  cudaError_t err=cudaFree(assembly_device.map_arena);
  if(err!=cudaSuccess){fprintf(stderr,"[CCX-elements] FATAL map release: %s\n",cudaGetErrorString(err));return -2;}
 }
 assembly_device.map_arena=nullptr;assembly_device.map_bytes=0;assembly_device.separate_map=false;
 std::vector<unsigned char>().swap(assembly_device.map_snapshot);
 assembly_device.arena=nullptr;assembly_device.bytes=0;assembly_device.map_key=AssemblyKey{};
 assembly_device.x=nullptr;assembly_device.u=nullptr;assembly_device.s=nullptr;
 assembly_device.e=nullptr;assembly_device.nu=nullptr;assembly_device.ke=nullptr;assembly_device.out=nullptr;
 assembly_device.nl=nullptr;assembly_device.status=nullptr;assembly_device.bad=nullptr;
 assembly_device.owner=nullptr;assembly_device.ptr=nullptr;assembly_device.refs=nullptr;
 return 0;
}
// Release mutable values/results every phase; the immutable integer map has its
// own allocation. Extra reserve and a size cap bound its residence across LU.
int assembly_release_phase(bool retain_map,uint64_t reserve_bytes) noexcept{
 if(!retain_map||!assembly_device.separate_map||!assembly_device.map_valid)
  return assembly_release_device();
 if(assembly_device.arena){
  const cudaError_t err=cudaFree(assembly_device.arena);
  if(err!=cudaSuccess)return -2;
  assembly_device.arena=nullptr;assembly_device.bytes=0;
 }
 assembly_device.x=nullptr;assembly_device.u=nullptr;assembly_device.s=nullptr;
 assembly_device.e=nullptr;assembly_device.nu=nullptr;assembly_device.ke=nullptr;assembly_device.out=nullptr;
 assembly_device.nl=nullptr;assembly_device.status=nullptr;assembly_device.bad=nullptr;
 size_t free_bytes=0,total_bytes=0;
 if(cudaMemGetInfo(&free_bytes,&total_bytes)!=cudaSuccess)return -2;
 if(uint64_t(free_bytes)<reserve_bytes)return assembly_release_device();
 return 0;
}
int assembly_release() noexcept{
 assembly_host_cache.valid=false;
 std::vector<unsigned char>().swap(assembly_host_cache.input);
 std::vector<double>().swap(assembly_host_cache.output);
 return assembly_release_device();
}
/* Preserve element/jj/ll order within each original CPU worker, then worker
   zero assignment followed by workers 1..N. No floating point atomics. */
__global__ void ccx_assemble_stable_kernel(const double *ke,const uint32_t *ptr,
 const uint32_t *refs,const uint32_t *owner,int workers,size_t slots,double *out,int *bad){
 const size_t first=static_cast<size_t>(blockIdx.x)*blockDim.x+threadIdx.x;
 const size_t stride=static_cast<size_t>(blockDim.x)*gridDim.x;
 for(size_t slot=first;slot<slots;slot+=stride){
  const uint32_t begin=ptr[slot],end=ptr[slot+1];double result=0.0;
  for(int worker=0;worker<workers;++worker){
   double partial=0.0;
   for(uint32_t r=begin;r<end;++r){
    const uint32_t ref=refs[r],index=ref&UINT32_C(0x7fffffff);
    if(owner[index/465U]!=static_cast<uint32_t>(worker))continue;
    double value=ke[index];if(ref&UINT32_C(0x80000000))value=__dmul_rn(value,2.0);
    partial=__dadd_rn(partial,value);
   }
   if(worker==0)result=partial;else result=__dadd_rn(result,partial);
  }
  out[slot]=result;if(!isfinite(result))atomicExch(bad,1);
 }
}
bool assembly_mapping_valid(const AssemblyKey &key,size_t slots,const uint32_t *ptr,
 const uint32_t *refs,const uint32_t *owner){
 if(ptr[0]||static_cast<uint64_t>(ptr[slots])!=key.nref)return false;
 for(size_t s=0;s<slots;++s)if(ptr[s]>ptr[s+1]||static_cast<uint64_t>(ptr[s+1])>key.nref)return false;
 for(int p=0;p<key.ne;++p)if(owner[p]>=static_cast<uint32_t>(key.threads))return false;
 const uint64_t entries=static_cast<uint64_t>(key.ne)*465;
 for(uint64_t r=0;r<key.nref;++r)if(static_cast<uint64_t>(refs[r]&UINT32_C(0x7fffffff))>=entries)return false;
 return true;
}
}
/* revision is changed by the host after exact map input comparison fails.
   0 success; 1 whole pass fallback; -2 CUDA failure requires process stop. */
/* No CUDA initialization: the host uses this capability before building its
 * expensive map. Missing export in an older DLL means legacy limits. */
extern "C" __declspec(dllexport) int __cdecl ccx_elements_assembly_limits_v2(
 uint64_t *device_cap,uint64_t *host_map_cap,int *phase_release){
 struct ccx_assembly_memory_policy policy;
 if(!device_cap||!host_map_cap||!phase_release||!ccx_assembly_memory_policy_read(&policy))return 1;
 *device_cap=policy.device_cap;*host_map_cap=policy.host_map_cap;*phase_release=policy.phase_release;return 0;
}
extern "C" __declspec(dllexport) int __cdecl ccx_elements_assembly_release_v1(){
 std::lock_guard<std::mutex> guard(element_mutex);return assembly_release();
}
extern "C" __declspec(dllexport) int __cdecl ccx_elements_assemble_legacy_v1(
 int ne,const double *co,const double *u,const double *stress,const double *young,
 const double *poisson,const int *nlgeom,int *status,int neq,int nz,int threads,
 const uint32_t *ptr,const uint32_t *refs,const uint32_t *owner,uint64_t nref,
 uint64_t revision,int allow_reuse,double *ad,double *au){
 std::lock_guard<std::mutex> guard(element_mutex);
 const auto begin=std::chrono::steady_clock::now();
 uint64_t upload_bytes=0,download_bytes=0,requested_bytes=0,released_bytes=0;
 double kernel_s=0.0,aggregate_s=0.0;bool output_committed=false;
 bool retain_map=false,map_hit=false;uint64_t map_reserve=UINT64_C(2)*1024*1024*1024;
 struct ccx_assembly_memory_policy policy{};
 auto log=[&](int result,const char *cache,const char *reason){
  const double elapsed=std::chrono::duration<double>(std::chrono::steady_clock::now()-begin).count();
  fprintf(stderr,"[CCX-elements] operation=assembly elements=%d result=%d input_cache=%s cache_enabled=%d revision=%llu nref=%llu upload_bytes=%llu download_bytes=%llu kernel_s=%.9f aggregate_s=%.9f device_bytes=%llu backend_total_seconds=%.9f reason=%s requested_device_bytes=%llu released_device_bytes=%llu phase_release=%d reserve_bytes=%llu map_cache_enabled=%d map_cache=%s retained_map_bytes=%llu map_reserve_bytes=%llu\n",
   ne,result,cache,allow_reuse,(unsigned long long)revision,(unsigned long long)nref,
   (unsigned long long)upload_bytes,(unsigned long long)download_bytes,kernel_s,aggregate_s,
   (unsigned long long)assembly_device.allocated_bytes(),elapsed,reason,
   (unsigned long long)requested_bytes,(unsigned long long)released_bytes,policy.phase_release,
   (unsigned long long)policy.device_reserve,retain_map?1:0,map_hit?"hit":"miss",
   (unsigned long long)assembly_device.map_bytes,(unsigned long long)map_reserve);fflush(stderr);
 };
 auto fallback=[&](const char *reason){int released=assembly_release();int result=released?released:1;log(result,"miss",reason);return result;};
 try{
  if(!ccx_assembly_memory_policy_read(&policy))return fallback("invalid_memory_policy");
  const char* map_setting=getenv("CCX_GPU_ASSEMBLY_MAP_CACHE");
  if(map_setting&&*map_setting&&strcmp(map_setting,"0")&&strcmp(map_setting,"1"))
   return fallback("invalid_map_cache_policy");
  const char* reserve_setting=getenv("CCX_GPU_ASSEMBLY_MAP_CACHE_RESERVE_MB");
  if(reserve_setting&&*reserve_setting){
   char* end=nullptr;const unsigned long long mb=strtoull(reserve_setting,&end,10);
   if(end==reserve_setting||*end||mb<1024||mb>65536)return fallback("invalid_map_cache_reserve");
   map_reserve=uint64_t(mb)*1024*1024;
  }
  if(ne<=0||neq<0||nz<0||threads<=0||(allow_reuse!=0&&allow_reuse!=1)||!co||!u||!stress||
     !young||!poisson||!nlgeom||!status||!ptr||!owner||(nref&&!refs)||(neq&&!ad)||(nz&&!au)||nref>UINT32_MAX)
   return fallback("invalid_arguments");
  const uint64_t slots64=static_cast<uint64_t>(neq)+nz,entries=static_cast<uint64_t>(ne)*465;
  if(!slots64||entries>UINT64_C(0x80000000))return fallback("index_capacity");
  const uint64_t bytes64=(static_cast<uint64_t>(ne)*557+slots64)*sizeof(double)+
   (static_cast<uint64_t>(ne)*3+slots64+1+nref+1)*sizeof(uint32_t);
  requested_bytes=bytes64;
  if(bytes64>policy.device_cap||bytes64>static_cast<uint64_t>(std::numeric_limits<size_t>::max()))
   return fallback("device_capacity");
  const size_t slots=static_cast<size_t>(slots64),count=static_cast<size_t>(ne);
  const AssemblyKey key{ne,neq,nz,threads,nref,revision};
  const uint64_t map_bytes64=(slots64+1+nref+uint64_t(ne))*sizeof(uint32_t);
  retain_map=policy.phase_release&&map_setting&&!strcmp(map_setting,"1")&&
             map_bytes64<=UINT64_C(768)*1024*1024;
  map_hit=retain_map&&assembly_device.exact_map(key,slots,ptr,refs,owner);
  const AssemblyPart part[6]={{co,count*30*sizeof(double)},{u,count*30*sizeof(double)},
   {stress,count*24*sizeof(double)},{young,count*4*sizeof(double)},
   {poisson,count*4*sizeof(double)},{nlgeom,count*sizeof(int)}};
  if(allow_reuse&&(!retain_map||map_hit)&&assembly_host_cache.matches(key,part)){
   // The CPU cache is valid even after all assembly device storage is freed.
   if(policy.phase_release){
    const size_t before=assembly_device.allocated_bytes();
    if(assembly_release_phase(retain_map,map_reserve)){assembly_host_cache.valid=false;log(-2,"hit","device_release_failure");return -2;}
    released_bytes=before-assembly_device.allocated_bytes();
   }
   if(neq)memcpy(ad,assembly_host_cache.output.data(),static_cast<size_t>(neq)*sizeof(double));
   if(nz)memcpy(au,assembly_host_cache.output.data()+neq,static_cast<size_t>(nz)*sizeof(double));
   memset(status,0,count*sizeof(int));log(0,"hit","exact_inputs");return 0;
  }
  assembly_host_cache.valid=false;
  if(policy.phase_release&&!allow_reuse){
   std::vector<unsigned char>().swap(assembly_host_cache.input);
   std::vector<double>().swap(assembly_host_cache.output);
  }
  const bool same_map=retain_map?map_hit:(assembly_device.map_valid&&assembly_device.map_key.same(key));
  if(!same_map&&!assembly_mapping_valid(key,slots,ptr,refs,owner))return fallback("invalid_mapping");
  if(!same_map)assembly_device.map_valid=false;
  size_t input_bytes=0;for(int i=0;i<6;++i)input_bytes+=part[i].bytes;
  if(allow_reuse){assembly_host_cache.input.resize(input_bytes);assembly_host_cache.output.resize(slots);}
  assembly_device.guard_device();
  if(!assembly_device.ensure(static_cast<size_t>(bytes64),policy,retain_map,static_cast<size_t>(map_bytes64)))return fallback("device_memory_reserve");
  assembly_device.bind(ne,slots,nref);assembly_device.ensure_events();
  if(!assembly_device.map_valid||!assembly_device.map_key.same(key)){
   assembly_device.map_valid=false;
   checked(cudaMemcpy(assembly_device.ptr,ptr,(slots+1)*sizeof(uint32_t),cudaMemcpyHostToDevice),"assembly upload ptr");
   upload_bytes+=(slots64+1)*sizeof(uint32_t);
   if(nref){
    checked(cudaMemcpy(assembly_device.refs,refs,static_cast<size_t>(nref)*sizeof(uint32_t),cudaMemcpyHostToDevice),"assembly upload refs");
    upload_bytes+=nref*sizeof(uint32_t);
   }
   checked(cudaMemcpy(assembly_device.owner,owner,count*sizeof(uint32_t),cudaMemcpyHostToDevice),"assembly upload owner");
   upload_bytes+=count*sizeof(uint32_t);
   if(retain_map)assembly_device.remember_map(key,slots,ptr,refs,owner);
   assembly_device.map_key=key;assembly_device.map_valid=true;
  }
  void *dest[6]={assembly_device.x,assembly_device.u,assembly_device.s,assembly_device.e,assembly_device.nu,assembly_device.nl};
  for(int i=0;i<6;++i){
   checked(cudaMemcpy(dest[i],part[i].data,part[i].bytes,cudaMemcpyHostToDevice),"assembly upload kernel input");
   upload_bytes+=part[i].bytes;
  }
  checked(cudaEventRecord(assembly_device.start),"assembly Ke timer start");
  ccx_c3d10_stiffness_kernel<<<static_cast<unsigned>(ne),128>>>(assembly_device.x,
   assembly_device.u,assembly_device.s,assembly_device.e,assembly_device.nu,
   assembly_device.nl,assembly_device.ke,assembly_device.status,count);
  checked(cudaGetLastError(),"assembly launch Ke");
  checked(cudaEventRecord(assembly_device.stop),"assembly Ke timer stop");
  checked(cudaMemcpy(status,assembly_device.status,count*sizeof(int),cudaMemcpyDeviceToHost),"assembly download status");
  download_bytes+=count*sizeof(int);float ms=0;
  checked(cudaEventElapsedTime(&ms,assembly_device.start,assembly_device.stop),"assembly Ke elapsed");
  kernel_s=static_cast<double>(ms)*0.001;
  for(int p=0;p<ne;++p)if(status[p])return fallback("element_status");
  checked(cudaMemset(assembly_device.bad,0,sizeof(int)),"assembly clear aggregate status");
  checked(cudaEventRecord(assembly_device.start),"assembly aggregate timer start");
  const unsigned blocks=static_cast<unsigned>(std::min<uint64_t>((slots64+127)/128,65535));
  ccx_assemble_stable_kernel<<<blocks,128>>>(assembly_device.ke,assembly_device.ptr,
   assembly_device.refs,assembly_device.owner,threads,slots,assembly_device.out,assembly_device.bad);
  checked(cudaGetLastError(),"assembly launch aggregate");
  checked(cudaEventRecord(assembly_device.stop),"assembly aggregate timer stop");
  int aggregate_bad=0;
  checked(cudaMemcpy(&aggregate_bad,assembly_device.bad,sizeof(int),cudaMemcpyDeviceToHost),"assembly download aggregate status");
  download_bytes+=sizeof(int);
  checked(cudaEventElapsedTime(&ms,assembly_device.start,assembly_device.stop),"assembly aggregate elapsed");
  aggregate_s=static_cast<double>(ms)*0.001;
  if(aggregate_bad)return fallback("nonfinite_aggregate");
  // Every recoverable guard has completed before the first output write.
  // A subsequent error is fatal rather than falling back onto partial ad/au.
  output_committed=true;
  if(neq){
   checked(cudaMemcpy(ad,assembly_device.out,static_cast<size_t>(neq)*sizeof(double),cudaMemcpyDeviceToHost),"assembly download diagonal");
   download_bytes+=static_cast<uint64_t>(neq)*sizeof(double);
  }
  if(nz){
   checked(cudaMemcpy(au,assembly_device.out+neq,static_cast<size_t>(nz)*sizeof(double),cudaMemcpyDeviceToHost),"assembly download offdiagonal");
   download_bytes+=static_cast<uint64_t>(nz)*sizeof(double);
  }
  if(allow_reuse){
   size_t offset=0;
   for(int i=0;i<6;++i){memcpy(assembly_host_cache.input.data()+offset,part[i].data,part[i].bytes);offset+=part[i].bytes;}
   if(neq)memcpy(assembly_host_cache.output.data(),ad,static_cast<size_t>(neq)*sizeof(double));
   if(nz)memcpy(assembly_host_cache.output.data()+neq,au,static_cast<size_t>(nz)*sizeof(double));
   assembly_host_cache.key=key;assembly_host_cache.valid=true;
  }
  if(policy.phase_release){
   const size_t before=assembly_device.allocated_bytes();
   if(assembly_release_phase(retain_map,map_reserve)){assembly_host_cache.valid=false;log(-2,"miss","device_release_failure");return -2;}
   released_bytes=before-assembly_device.allocated_bytes();
  }
  log(0,"miss","computed");return 0;
 }catch(const std::bad_alloc&){
  if(output_committed){assembly_host_cache.valid=false;log(-2,"miss","host_allocation_after_commit");return -2;}
  return fallback("host_allocation");
 }catch(const std::length_error&){
  if(output_committed){assembly_host_cache.valid=false;log(-2,"miss","host_capacity_after_commit");return -2;}
  return fallback("host_capacity");
 }
 catch(const CcxCudaError &e){
  assembly_host_cache.valid=false;
  if(e.code==cudaErrorMemoryAllocation&&!output_committed){(void)cudaGetLastError();return fallback("cuda_allocation");}
  assembly_device.map_valid=false;fprintf(stderr,"[CCX-elements] FATAL CUDA assembly: %s\n",e.what());
  log(-2,"miss","cuda_failure");return -2;
 }catch(const std::exception &e){
  assembly_host_cache.valid=false;assembly_device.map_valid=false;
  fprintf(stderr,"[CCX-elements] FATAL assembly: %s\n",e.what());log(-2,"miss","backend_failure");return -2;
 }
}
#endif
