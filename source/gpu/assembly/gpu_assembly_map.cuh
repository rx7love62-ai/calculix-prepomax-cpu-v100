#ifndef CCX_GPU_ASSEMBLY_MAP_CUH
#define CCX_GPU_ASSEMBLY_MAP_CUH
/* Integer-only symbolic mapping. The caller's allocator owns every returned
 * host buffer; no allocation crosses the MSVC/GCC CRT ownership boundary.
 * Include after assembly_backend.cuh in the isolated CUDA translation unit. */
#include "assembly_map.h"
#include <cub/device/device_radix_sort.cuh>
#include <cub/device/device_scan.cuh>

namespace {
constexpr uint64_t gpu_map_device_cap = UINT64_C(6)*1024*1024*1024;
constexpr uint64_t gpu_map_device_reserve = UINT64_C(1)*1024*1024*1024;

struct GpuMapArena {
 unsigned char *data=nullptr;size_t bytes=0;
 cudaError_t close() noexcept {
  if(!data)return cudaSuccess;
  cudaError_t error=cudaFree(data);
  // A failed release is fatal to the caller. Do not retry it implicitly.
  data=nullptr;bytes=0;return error;
 }
 ~GpuMapArena(){if(data){cudaError_t error=close();if(error!=cudaSuccess)
  fprintf(stderr,"[CCX-GPU-map] FATAL destructor release: %s\n",cudaGetErrorString(error));}}
 GpuMapArena()=default;
 GpuMapArena(const GpuMapArena&)=delete;
 GpuMapArena& operator=(const GpuMapArena&)=delete;
};
struct GpuMapHostOwner {
 ccx_am_map map{};
 explicit GpuMapHostOwner(const ccx_am_allocator &allocator){map.allocator=allocator;}
 ~GpuMapHostOwner(){ccx_am_destroy(&map);}
 void detach(){memset(&map,0,sizeof(map));}
};

// All layout offsets, including CUB scratch, are aligned to cudaMalloc's
// 256-byte alignment. Every addition is checked before converting to size_t.
bool gpu_map_region(uint64_t bytes,uint64_t *cursor,size_t *offset){
 if(*cursor>UINT64_MAX-255)return false;
 uint64_t aligned=(*cursor+255)&~UINT64_C(255);
 if(bytes>UINT64_MAX-aligned||aligned+bytes>SIZE_MAX)return false;
 *offset=static_cast<size_t>(aligned);*cursor=aligned+bytes;return true;
}

// One block processes an element, sharing its 30 active-DOF entries. The
// candidate array index is element -> j -> l(j..29), exactly the host walk's
// source order. Stable sort by slot consequently preserves each ref sequence.
__global__ void ccx_gpu_map_candidates_kernel(
 uint32_t count,uint32_t nk,uint32_t neq,const int *ids,const int *ipkon,
 const int *kon,const int *nactdof,const int *jq,const int *irow,
 uint32_t *keys,uint32_t *refs,uint32_t *histogram,int *bad){
 __shared__ int dof[30];
 __shared__ int element_bad;
 for(uint32_t p=blockIdx.x;p<count;p+=gridDim.x){
  if(threadIdx.x==0)element_bad=0;
  __syncthreads();
  if(threadIdx.x<30){
   const int component=static_cast<int>(threadIdx.x);
   const int element=ids[p]-1;
   const int node=kon[static_cast<size_t>(ipkon[element])+component/3];
   int value=0;
   if(node<1||static_cast<uint32_t>(node)>nk){
    atomicCAS(&element_bad,0,CCX_AM_BOUNDS);atomicCAS(bad,0,CCX_AM_BOUNDS);
   }else{
    value=nactdof[(static_cast<size_t>(node)-1)*4+component%3+1];
    if(value<0&&value%2!=0){atomicCAS(&element_bad,0,CCX_AM_MPC);atomicCAS(bad,0,CCX_AM_MPC);}
    if(value>0&&static_cast<uint32_t>(value)>neq){atomicCAS(&element_bad,0,CCX_AM_BOUNDS);atomicCAS(bad,0,CCX_AM_BOUNDS);}
   }
   dof[component]=value;
  }
  __syncthreads();
  for(uint32_t ordinal=threadIdx.x;ordinal<CCX_AM_KE;ordinal+=blockDim.x){
   const size_t destination=static_cast<size_t>(p)*CCX_AM_KE+ordinal;
   keys[destination]=UINT32_MAX;refs[destination]=0;
   if(element_bad)continue;
   int j=0,remainder=static_cast<int>(ordinal);
   while(remainder>=30-j){remainder-=30-j;++j;}
   const int l=j+remainder,d1=dof[j],d2=dof[l];
   if(d1<=0||d2<=0)continue;
   uint32_t slot;
   if(d1==d2)slot=static_cast<uint32_t>(d1)-1;
   else{
    const int column=d1<d2?d1:d2,row=d1<d2?d2:d1;
    uint32_t lo=static_cast<uint32_t>(jq[column-1])-1;
    uint32_t hi=static_cast<uint32_t>(jq[column])-1;
    const uint32_t end=hi;
    while(lo<hi){const uint32_t mid=lo+(hi-lo)/2;if(irow[mid]<row)lo=mid+1;else hi=mid;}
    if(lo==end||irow[lo]!=row){atomicCAS(bad,0,CCX_AM_PATTERN);continue;}
    slot=neq+lo;
   }
   const uint32_t source=p*CCX_AM_KE+static_cast<uint32_t>(l*(l+1)/2+j);
   const uint32_t doubled=(d1==d2&&j!=l)?CCX_AM_DOUBLE:0;
   keys[destination]=slot;refs[destination]=source|doubled;
   // Integer counts only. M < INT_MAX bounds every bin and its prefix sum.
   atomicAdd(histogram+slot,UINT32_C(1));
  }
  __syncthreads();
 }
}

// CPU validation is linear in the already supplied CSC pattern, and preserves
// the existing public map contract. Expensive per-element-pair searches move
// to the GPU. The returned owner sequence uses the original worker partition.
int gpu_map_owner_and_coverage(const ccx_am_input &a,uint32_t *owner){
 uint32_t p=0,t=0;
 for(uint32_t e=0;e<a.ne;++e){
  const int offset=a.ipkon[e];if(offset<0)continue;
  while(t<a.nthreads&&e>static_cast<uint32_t>(a.nebpar[t]))++t;
  if(t==a.nthreads||e<static_cast<uint32_t>(a.neapar[t])||p>=a.count||a.ids[p]!=static_cast<int>(e)+1)
   return CCX_AM_COVERAGE;
  if(static_cast<size_t>(offset)>a.nkon||a.nkon-static_cast<size_t>(offset)<10)
   return CCX_AM_BOUNDS;
  owner[p++]=t;
 }
 return p==a.count?CCX_AM_OK:CCX_AM_COVERAGE;
}
}

// Return 0 only after all device work and release succeed; otherwise out is
// untouched. Positive CCX_AM_* permits complete CPU fallback. -2 means stop.
extern "C" __declspec(dllexport) int __cdecl ccx_elements_build_map_v1(
 const struct ccx_am_input *input,const struct ccx_am_allocator *host_allocator,
 uint64_t host_cap_bytes,struct ccx_am_map *out){
 std::lock_guard<std::mutex> guard(element_mutex);
 const auto begin=std::chrono::steady_clock::now();
 uint64_t requested=0,upload=0,download=0;
 uint32_t items=0,used=0;
 double validation_s=0,upload_s=0,generate_s=0,scan_s=0,sort_download_s=0;
 const char *reason="invalid_arguments";
 if(!input||!host_allocator||!host_allocator->alloc||!host_allocator->free||
    !out||out->ptr||out->ref||out->owner||!host_cap_bytes)return CCX_AM_BAD_INPUT;
 GpuMapHostOwner result(*host_allocator);GpuMapArena arena;
 auto elapsed=[](const std::chrono::steady_clock::time_point &t){return std::chrono::duration<double>(std::chrono::steady_clock::now()-t).count();};
 int status=CCX_AM_BAD_INPUT;
 try{
  auto build=[&]()->int {
   uint32_t slots=0;
   int valid=ccx_am_validate(input,&slots);
   if(valid){reason="input_validation";return valid;}
   const ccx_am_input &a=*input;
   const uint64_t count64=static_cast<uint64_t>(a.count)*CCX_AM_KE;
   if(count64>=INT_MAX||slots>=static_cast<uint32_t>(INT_MAX)){
    reason="index_capacity";return CCX_AM_TOO_LARGE;
   }
   items=static_cast<uint32_t>(count64);used=static_cast<uint32_t>(a.jq[a.neq])-1;
   const uint64_t ptrbytes=(static_cast<uint64_t>(slots)+1)*sizeof(uint32_t);
   const uint64_t ownerbytes=static_cast<uint64_t>(a.count)*sizeof(uint32_t);
   if(ptrbytes+ownerbytes>host_cap_bytes||ptrbytes>SIZE_MAX||ownerbytes>SIZE_MAX){
    reason="host_capacity";return CCX_AM_TOO_LARGE;
   }
   result.map.nslots=slots;result.map.count=a.count;result.map.nthreads=a.nthreads;
   result.map.ptr=static_cast<uint32_t*>(host_allocator->alloc(host_allocator->ctx,static_cast<size_t>(ptrbytes)));
   result.map.owner=static_cast<uint32_t*>(host_allocator->alloc(host_allocator->ctx,static_cast<size_t>(ownerbytes)));
   if(!result.map.ptr||!result.map.owner){reason="host_allocation";return CCX_AM_NO_MEMORY;}
   valid=gpu_map_owner_and_coverage(a,result.map.owner);
   if(valid){reason="element_coverage";return valid;}
   validation_s=elapsed(begin);

   assembly_device.guard_device();
   cub::DoubleBuffer<uint32_t> query_keys(nullptr,nullptr),query_refs(nullptr,nullptr);
   size_t sort_scratch=0,scan_scratch=0;
   checked(cub::DeviceRadixSort::SortPairs(nullptr,sort_scratch,query_keys,query_refs,
           static_cast<int>(items),0,32),"GPU map sort scratch query");
   checked(cub::DeviceScan::ExclusiveSum(nullptr,scan_scratch,
           static_cast<uint32_t*>(nullptr),static_cast<uint32_t*>(nullptr),
           static_cast<int>(slots+1)),"GPU map scan scratch query");
   const size_t scratch_bytes=std::max(sort_scratch,scan_scratch);
   enum {IDS,IPKON,KON,DOF,JQ,IROW,KEY0,KEY1,REF0,REF1,PTR,BAD,SCRATCH,REGIONS};
   size_t offset[REGIONS]{};uint64_t cursor=0;
   const uint64_t sizes[REGIONS]={
    static_cast<uint64_t>(a.count)*sizeof(int),static_cast<uint64_t>(a.ne)*sizeof(int),
    static_cast<uint64_t>(a.nkon)*sizeof(int),static_cast<uint64_t>(a.nk)*4*sizeof(int),
    (static_cast<uint64_t>(a.neq)+1)*sizeof(int),static_cast<uint64_t>(used)*sizeof(int),
    count64*sizeof(uint32_t),count64*sizeof(uint32_t),count64*sizeof(uint32_t),count64*sizeof(uint32_t),
    ptrbytes,sizeof(int),static_cast<uint64_t>(scratch_bytes)};
   for(int i=0;i<REGIONS;++i)if(!gpu_map_region(sizes[i],&cursor,&offset[i])){
    reason="layout_overflow";return CCX_AM_TOO_LARGE;
   }
   requested=cursor;
   if(requested>gpu_map_device_cap){reason="device_capacity";return CCX_AM_TOO_LARGE;}
   size_t free_bytes=0,total_bytes=0;
   checked(cudaMemGetInfo(&free_bytes,&total_bytes),"GPU map free memory");
   if(static_cast<uint64_t>(free_bytes)<requested+gpu_map_device_reserve){
    reason="device_memory_reserve";return CCX_AM_NO_MEMORY;
   }
   void *allocation=nullptr;
   checked(cudaMalloc(&allocation,static_cast<size_t>(requested)),"GPU map arena allocation");
   arena.data=static_cast<unsigned char*>(allocation);arena.bytes=static_cast<size_t>(requested);
   auto d_int=[&](int i){return reinterpret_cast<int*>(arena.data+offset[i]);};
   auto d_uint=[&](int i){return reinterpret_cast<uint32_t*>(arena.data+offset[i]);};
   void *scratch=arena.data+offset[SCRATCH];
   const auto upload_begin=std::chrono::steady_clock::now();
   const void *sources[6]={a.ids,a.ipkon,a.kon,a.nactdof,a.jq,a.irow};
   for(int i=IDS;i<=IROW;++i)if(sizes[i]){
    checked(cudaMemcpy(arena.data+offset[i],sources[i],static_cast<size_t>(sizes[i]),cudaMemcpyHostToDevice),"GPU map upload structure");
    upload+=sizes[i];
   }
   checked(cudaMemset(d_uint(PTR),0,static_cast<size_t>(ptrbytes)),"GPU map clear histogram");
   checked(cudaMemset(d_int(BAD),0,sizeof(int)),"GPU map clear status");
   upload_s=elapsed(upload_begin);
   const auto generate_begin=std::chrono::steady_clock::now();
   const unsigned blocks=std::min<unsigned>(a.count,65535u);
   ccx_gpu_map_candidates_kernel<<<blocks,128>>>(a.count,a.nk,a.neq,d_int(IDS),d_int(IPKON),
    d_int(KON),d_int(DOF),d_int(JQ),d_int(IROW),d_uint(KEY0),d_uint(REF0),d_uint(PTR),d_int(BAD));
   checked(cudaGetLastError(),"GPU map candidate launch");
   int mapping_error=0;
   checked(cudaMemcpy(&mapping_error,d_int(BAD),sizeof(int),cudaMemcpyDeviceToHost),"GPU map status download");
   download+=sizeof(int);generate_s=elapsed(generate_begin);
   if(mapping_error){reason="candidate_validation";return mapping_error;}
   const auto scan_begin=std::chrono::steady_clock::now();
   size_t scan_available=scratch_bytes;
   checked(cub::DeviceScan::ExclusiveSum(scratch,scan_available,d_uint(PTR),d_uint(PTR),
           static_cast<int>(slots+1)),"GPU map exclusive scan");
   checked(cudaMemcpy(&result.map.nref,d_uint(PTR)+slots,sizeof(uint32_t),cudaMemcpyDeviceToHost),"GPU map reference count download");
   download+=sizeof(uint32_t);scan_s=elapsed(scan_begin);
   if(result.map.nref>items){reason="reference_count";return CCX_AM_COVERAGE;}
   const uint64_t refbytes=static_cast<uint64_t>(result.map.nref)*sizeof(uint32_t);
   if(ptrbytes+ownerbytes+refbytes>host_cap_bytes||refbytes>SIZE_MAX){
    reason="host_reference_capacity";return CCX_AM_TOO_LARGE;
   }
   if(refbytes){
    result.map.ref=static_cast<uint32_t*>(host_allocator->alloc(host_allocator->ctx,static_cast<size_t>(refbytes)));
    if(!result.map.ref){reason="host_reference_allocation";return CCX_AM_NO_MEMORY;}
   }
   result.map.allocated_bytes=ptrbytes+ownerbytes+refbytes;
   const auto sort_begin=std::chrono::steady_clock::now();
   cub::DoubleBuffer<uint32_t> keys(d_uint(KEY0),d_uint(KEY1)),refs(d_uint(REF0),d_uint(REF1));
   size_t sort_available=scratch_bytes;
   checked(cub::DeviceRadixSort::SortPairs(scratch,sort_available,keys,refs,
           static_cast<int>(items),0,32),"GPU map stable radix sort");
   checked(cudaMemcpy(result.map.ptr,d_uint(PTR),static_cast<size_t>(ptrbytes),cudaMemcpyDeviceToHost),"GPU map pointer download");
   download+=ptrbytes;
   if(refbytes){
    checked(cudaMemcpy(result.map.ref,refs.Current(),static_cast<size_t>(refbytes),cudaMemcpyDeviceToHost),"GPU map reference download");
    download+=refbytes;
   }
   sort_download_s=elapsed(sort_begin);
   if(result.map.ptr[0]!=0||result.map.ptr[slots]!=result.map.nref){
    reason="pointer_readback";return CCX_AM_PATTERN;
   }
   reason="stable_integer_map";return CCX_AM_OK;
  };
  status=build();
 }catch(const std::bad_alloc&){status=CCX_AM_NO_MEMORY;reason="host_exception_allocation";}
 catch(const CcxCudaError &error){
  if(error.code==cudaErrorMemoryAllocation){(void)cudaGetLastError();status=CCX_AM_NO_MEMORY;reason="cuda_allocation";}
  else{status=-2;reason="cuda_failure";fprintf(stderr,"[CCX-GPU-map] FATAL %s\n",error.what());}
 }catch(const std::exception &error){status=-2;reason="backend_failure";fprintf(stderr,"[CCX-GPU-map] FATAL %s\n",error.what());}
 const uint64_t released=arena.bytes;
 const cudaError_t release_error=arena.close();
 if(release_error!=cudaSuccess){status=-2;reason="device_release_failure";fprintf(stderr,"[CCX-GPU-map] FATAL release: %s\n",cudaGetErrorString(release_error));}
 fprintf(stderr,"[CCX-GPU-map] result=%d reason=%s elements=%u items=%u slots=%u refs=%u host_bytes=%llu requested_device_bytes=%llu released_device_bytes=%llu upload_bytes=%llu download_bytes=%llu validation_seconds=%.9f upload_seconds=%.9f generate_seconds=%.9f scan_seconds=%.9f sort_download_seconds=%.9f total_seconds=%.9f\n",
  status,reason,input->count,items,result.map.nslots,result.map.nref,
  (unsigned long long)result.map.allocated_bytes,(unsigned long long)requested,
  (unsigned long long)(release_error==cudaSuccess?released:0),(unsigned long long)upload,(unsigned long long)download,
  validation_s,upload_s,generate_s,scan_s,sort_download_s,elapsed(begin));fflush(stderr);
 if(status==CCX_AM_OK){*out=result.map;result.detach();}
 return status;
}
#endif
