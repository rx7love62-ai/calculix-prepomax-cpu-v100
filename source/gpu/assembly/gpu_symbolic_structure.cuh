#ifndef CCX_GPU_SYMBOLIC_STRUCTURE_CUH
#define CCX_GPU_SYMBOLIC_STRUCTURE_CUH
/* Integer-only CSC construction for ordinary C3D10 and monotone CPU-numbered
 * unconstrained mechanical DOFs. No stiffness or convergence formula changes. */
#include "gpu_symbolic_abi.h"
#include <cub/device/device_select.cuh>
#include <vector>
namespace {
constexpr uint64_t symbolic_device_cap=UINT64_C(6)*1024*1024*1024;
constexpr uint64_t symbolic_reserve=UINT64_C(1)*1024*1024*1024;
struct SymbolicHostOwner {
 ccx_symbolic_output out{};const ccx_symbolic_input &in;
 explicit SymbolicHostOwner(const ccx_symbolic_input &a):in(a){}
 ~SymbolicHostOwner(){if(out.jq)in.release(in.allocator_context,out.jq);if(out.icol)in.release(in.allocator_context,out.icol);if(out.irow)in.release(in.allocator_context,out.irow);}
 void detach(){out={};}
};
__global__ void symbolic_node_pairs(int elements,const int *nodes,uint64_t *keys){
 const uint64_t n=static_cast<uint64_t>(elements)*100;
 for(uint64_t i=static_cast<uint64_t>(blockIdx.x)*blockDim.x+threadIdx.x;i<n;i+=static_cast<uint64_t>(gridDim.x)*blockDim.x){
  const uint64_t e=i/100;const unsigned p=static_cast<unsigned>(i%100);
  keys[i]=(static_cast<uint64_t>(static_cast<unsigned>(nodes[e*10+p/10]-1))<<32)|static_cast<unsigned>(nodes[e*10+p%10]-1);
 }
}
__global__ void symbolic_node_counts(int count,const uint64_t *keys,int *ptr){
 for(uint64_t i=static_cast<uint64_t>(blockIdx.x)*blockDim.x+threadIdx.x;i<static_cast<uint64_t>(count);i+=static_cast<uint64_t>(gridDim.x)*blockDim.x)atomicAdd(ptr+static_cast<unsigned>(keys[i]>>32),1);
}
__global__ void symbolic_dof_counts(int nk,const int *dof,const uint64_t *keys,const int *ptr,int *counts){
 for(int n=blockIdx.x*blockDim.x+threadIdx.x;n<nk;n+=gridDim.x*blockDim.x){
  for(int d=1;d<=3;++d){const int column=dof[static_cast<size_t>(n)*4+d];if(column<=0)continue;
   int count=0;
   for(int j=ptr[n];j<ptr[n+1];++j){const unsigned other=static_cast<unsigned>(keys[j]);for(int k=1;k<=3;++k)count+=dof[static_cast<size_t>(other)*4+k]>column;}
   counts[column-1]=count;
  }
 }
}
__global__ void symbolic_rows(int nk,const int *dof,const uint64_t *keys,const int *ptr,const int *jq,int *rows){
 for(int n=blockIdx.x*blockDim.x+threadIdx.x;n<nk;n+=gridDim.x*blockDim.x){
  for(int d=1;d<=3;++d){const int column=dof[static_cast<size_t>(n)*4+d];if(column<=0)continue;int out=jq[column-1];
   for(int j=ptr[n];j<ptr[n+1];++j){const unsigned other=static_cast<unsigned>(keys[j]);for(int k=1;k<=3;++k){const int row=dof[static_cast<size_t>(other)*4+k];if(row>column)rows[out++]=row;}}
  }
 }
}
__global__ void symbolic_fortran_ptr(int neq,int *jq){for(int i=blockIdx.x*blockDim.x+threadIdx.x;i<=neq;i+=gridDim.x*blockDim.x)++jq[i];}
}
extern "C" __declspec(dllexport) int __cdecl ccx_symbolic_c3d10_v1(const ccx_symbolic_input *input,ccx_symbolic_output *output){
 if(!input||!output||!input->alloc||!input->release)return 1;
 const auto &a=*input;SymbolicHostOwner result(a);GpuMapArena arena,rows;
 const auto begin=std::chrono::steady_clock::now();auto elapsed=[](auto start){return std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count();};
 int status=1,active=0,unique=0;const char *reason="invalid_input";uint64_t requested=0,uploaded=0,downloaded=0;
 double validate_s=0,sort_s=0,expand_s=0,copy_s=0;
 std::lock_guard<std::mutex> guard(element_mutex);
 try {
  auto build=[&]()->int {
   if(a.nk<=0||a.nk>INT_MAX/4||a.ne<=0||a.neq<=0||a.neq>=INT_MAX||a.nkon<=0||!a.ipkon||!a.kon||!a.nactdof||!a.lakon)return 1;
   int previous=0;
   for(int n=0;n<a.nk;++n){if(a.nactdof[static_cast<size_t>(n)*4]!=0){reason="thermal_dof";return 1;}
    for(int d=1;d<=3;++d){const int v=a.nactdof[static_cast<size_t>(n)*4+d];if(v>0){if(v!=previous+1){reason="noncanonical_dof";return 1;}previous=v;}else if(v<0&&v%2){reason="mpc_dof";return 1;}}
   }
   if(previous!=a.neq){reason="dof_count";return 1;}
   for(int e=0;e<a.ne;++e){if(a.ipkon[e]<0)continue;if(a.ipkon[e]>a.nkon-10||memcmp(a.lakon+static_cast<size_t>(e)*8,"C3D10   ",8)){reason="element_scope";return 1;}++active;}
   if(!active||active>INT_MAX/100){reason="pair_capacity";return 1;}
   const int items=active*100;
   /* Compact connectivity is owned within this DLL and never crosses CRTs. */
   std::vector<int> nodes;nodes.reserve(static_cast<size_t>(active)*10);
   std::vector<unsigned char> used(static_cast<size_t>(a.nk),0);
   for(int e=0;e<a.ne;++e)if(a.ipkon[e]>=0)for(int j=0;j<10;++j){const int n=a.kon[static_cast<size_t>(a.ipkon[e])+j];if(n<1||n>a.nk){reason="node_bounds";return 1;}nodes.push_back(n);used[n-1]=1;}
   for(int n=0;n<a.nk;++n)if(!used[n])for(int d=1;d<=3;++d)if(a.nactdof[static_cast<size_t>(n)*4+d]>0){reason="uncovered_dof";return 1;}
   validate_s=elapsed(begin);
   /* cudaSetDevice selects only the configured V100. No persistent buffers or
    * element context are initialized for this integer-only operation. */
   assembly_device.guard_device();
   cub::DoubleBuffer<uint64_t> query_keys(nullptr,nullptr);size_t sort_bytes=0,unique_bytes=0,node_scan=0,dof_scan=0;
   checked(cub::DeviceRadixSort::SortKeys(nullptr,sort_bytes,query_keys,items,0,64),"symbolic sort query");
   checked(cub::DeviceSelect::Unique(nullptr,unique_bytes,static_cast<uint64_t*>(nullptr),static_cast<uint64_t*>(nullptr),static_cast<int*>(nullptr),items),"symbolic unique query");
   checked(cub::DeviceScan::ExclusiveSum(nullptr,node_scan,static_cast<int*>(nullptr),static_cast<int*>(nullptr),a.nk+1),"symbolic node scan query");
   checked(cub::DeviceScan::ExclusiveSum(nullptr,dof_scan,static_cast<int*>(nullptr),static_cast<int*>(nullptr),a.neq+1),"symbolic DOF scan query");
   size_t scratch_bytes=std::max(std::max(sort_bytes,unique_bytes),std::max(node_scan,dof_scan));
   enum{NODES,DOF,KEY0,KEY1,PTR,COUNTS,JQ,UNIQUE,SCRATCH,REGIONS};size_t offset[REGIONS]{};uint64_t cursor=0;
   const uint64_t sizes[REGIONS]={static_cast<uint64_t>(active)*40,static_cast<uint64_t>(a.nk)*16,static_cast<uint64_t>(items)*8,static_cast<uint64_t>(items)*8,(static_cast<uint64_t>(a.nk)+1)*4,(static_cast<uint64_t>(a.neq)+1)*4,(static_cast<uint64_t>(a.neq)+1)*4,4,static_cast<uint64_t>(scratch_bytes)};
   for(int i=0;i<REGIONS;++i)if(!gpu_map_region(sizes[i],&cursor,&offset[i])){reason="layout_overflow";return 1;}
   requested=cursor;
   if(cursor>symbolic_device_cap){reason="device_capacity";return 1;}
   size_t free_bytes=0,total_bytes=0;checked(cudaMemGetInfo(&free_bytes,&total_bytes),"symbolic memory preflight");
   if(free_bytes<cursor+symbolic_reserve){reason="device_reserve";return 2;}
   void *memory=nullptr;checked(cudaMalloc(&memory,static_cast<size_t>(cursor)),"symbolic arena allocate");arena.data=static_cast<unsigned char*>(memory);arena.bytes=static_cast<size_t>(cursor);
   auto ints=[&](int p){return reinterpret_cast<int*>(arena.data+offset[p]);};auto keys=[&](int p){return reinterpret_cast<uint64_t*>(arena.data+offset[p]);};void *scratch=arena.data+offset[SCRATCH];
   checked(cudaMemcpy(ints(NODES),nodes.data(),static_cast<size_t>(sizes[NODES]),cudaMemcpyHostToDevice),"symbolic upload connectivity");
   checked(cudaMemcpy(ints(DOF),a.nactdof,static_cast<size_t>(sizes[DOF]),cudaMemcpyHostToDevice),"symbolic upload DOFs");uploaded=sizes[NODES]+sizes[DOF];
   const unsigned blocks=static_cast<unsigned>(std::min((static_cast<uint64_t>(items)+255)/256,UINT64_C(65535)));
   auto sort_begin=std::chrono::steady_clock::now();symbolic_node_pairs<<<blocks,256>>>(active,ints(NODES),keys(KEY0));checked(cudaGetLastError(),"symbolic pairs launch");
   cub::DoubleBuffer<uint64_t> ordered(keys(KEY0),keys(KEY1));size_t available=scratch_bytes;
   checked(cub::DeviceRadixSort::SortKeys(scratch,available,ordered,items,0,64),"symbolic node sort");
   uint64_t *unique_keys=ordered.Alternate();available=scratch_bytes;
   checked(cub::DeviceSelect::Unique(scratch,available,ordered.Current(),unique_keys,ints(UNIQUE),items),"symbolic node unique");
   checked(cudaMemcpy(&unique,ints(UNIQUE),4,cudaMemcpyDeviceToHost),"symbolic unique count");downloaded+=4;
   if(unique<1||unique>items){reason="unique_count";return -2;}sort_s=elapsed(sort_begin);
   auto expand_begin=std::chrono::steady_clock::now();
   checked(cudaMemset(ints(PTR),0,static_cast<size_t>(sizes[PTR])),"symbolic node ptr zero");
   checked(cudaMemset(ints(COUNTS),0,static_cast<size_t>(sizes[COUNTS])),"symbolic DOF counts zero");
   symbolic_node_counts<<<blocks,256>>>(unique,unique_keys,ints(PTR));checked(cudaGetLastError(),"symbolic node counts launch");available=scratch_bytes;
   checked(cub::DeviceScan::ExclusiveSum(scratch,available,ints(PTR),ints(PTR),a.nk+1),"symbolic node ptr scan");
   unsigned node_blocks=static_cast<unsigned>(std::min((static_cast<uint64_t>(a.nk)+255)/256,UINT64_C(65535)));
   symbolic_dof_counts<<<node_blocks,256>>>(a.nk,ints(DOF),unique_keys,ints(PTR),ints(COUNTS));checked(cudaGetLastError(),"symbolic DOF counts launch");available=scratch_bytes;
   /* 9 * unique bounds the signed scan sum before any scan executes. */
   if(static_cast<uint64_t>(unique)*9>=INT_MAX){reason="nnz_capacity";return 1;}
   checked(cub::DeviceScan::ExclusiveSum(scratch,available,ints(COUNTS),ints(JQ),a.neq+1),"symbolic DOF ptr scan");
   checked(cudaMemcpy(&result.out.nnz,ints(JQ)+a.neq,4,cudaMemcpyDeviceToHost),"symbolic nnz download");downloaded+=4;
   if(result.out.nnz<0){reason="nnz_invalid";return -2;}
   const uint64_t row_bytes=static_cast<uint64_t>(result.out.nnz)*4;result.out.host_bytes=(static_cast<uint64_t>(a.neq)*2+1)*4+row_bytes;
   if(result.out.host_bytes>a.host_cap_bytes||cursor+row_bytes>symbolic_device_cap){reason="output_capacity";return 1;}
   checked(cudaMemGetInfo(&free_bytes,&total_bytes),"symbolic row memory preflight");if(free_bytes<row_bytes+symbolic_reserve){reason="row_reserve";return 2;}
   result.out.jq=static_cast<int*>(a.alloc(a.allocator_context,(static_cast<size_t>(a.neq)+1)*4));
   result.out.icol=static_cast<int*>(a.alloc(a.allocator_context,static_cast<size_t>(a.neq)*4));
   result.out.irow=static_cast<int*>(a.alloc(a.allocator_context,row_bytes?static_cast<size_t>(row_bytes):4));
   if(!result.out.jq||!result.out.icol||!result.out.irow){reason="host_allocation";return 2;}
   if(row_bytes){memory=nullptr;checked(cudaMalloc(&memory,static_cast<size_t>(row_bytes)),"symbolic rows allocate");rows.data=static_cast<unsigned char*>(memory);rows.bytes=static_cast<size_t>(row_bytes);requested+=row_bytes;
    symbolic_rows<<<node_blocks,256>>>(a.nk,ints(DOF),unique_keys,ints(PTR),ints(JQ),reinterpret_cast<int*>(rows.data));checked(cudaGetLastError(),"symbolic rows launch");}
   symbolic_fortran_ptr<<<node_blocks,256>>>(a.neq,ints(JQ));checked(cudaGetLastError(),"symbolic Fortran ptr launch");
   checked(cudaDeviceSynchronize(),"symbolic expansion sync");expand_s=elapsed(expand_begin);
   auto copy_begin=std::chrono::steady_clock::now();
   checked(cudaMemcpy(result.out.jq,ints(JQ),(static_cast<size_t>(a.neq)+1)*4,cudaMemcpyDeviceToHost),"symbolic jq download");
   checked(cudaMemcpy(result.out.icol,ints(COUNTS),static_cast<size_t>(a.neq)*4,cudaMemcpyDeviceToHost),"symbolic icol download");
   if(row_bytes)checked(cudaMemcpy(result.out.irow,rows.data,static_cast<size_t>(row_bytes),cudaMemcpyDeviceToHost),"symbolic irow download");downloaded+=result.out.host_bytes;
   if(result.out.jq[0]!=1||result.out.jq[a.neq]!=result.out.nnz+1){reason="ptr_readback";return -2;}
   copy_s=elapsed(copy_begin);reason="node_graph_expansion";return 0;
  };status=build();
 }catch(const std::bad_alloc&){status=2;reason="host_bad_alloc";}
 catch(const CcxCudaError &error){if(error.code==cudaErrorMemoryAllocation){(void)cudaGetLastError();status=2;reason="cuda_allocation";}else{status=-2;reason="cuda_failure";fprintf(stderr,"[CCX-GPU-symbolic] FATAL %s\n",error.what());}}
 catch(const std::exception &error){status=-2;reason="backend_failure";fprintf(stderr,"[CCX-GPU-symbolic] FATAL %s\n",error.what());}
 uint64_t released=arena.bytes+rows.bytes;cudaError_t row_release=rows.close(),arena_release=arena.close();
 if(row_release!=cudaSuccess||arena_release!=cudaSuccess){status=-2;reason="release_failure";released=0;}
 fprintf(stderr,"[CCX-GPU-symbolic] result=%d reason=%s elements=%d nodes=%d neq=%d unique_node_pairs=%d nnz=%d host_bytes=%llu requested_device_bytes=%llu released_device_bytes=%llu upload_bytes=%llu download_bytes=%llu validation_seconds=%.9f sort_seconds=%.9f expand_seconds=%.9f copy_seconds=%.9f total_seconds=%.9f\n",status,reason,active,a.nk,a.neq,unique,result.out.nnz,(unsigned long long)result.out.host_bytes,(unsigned long long)requested,(unsigned long long)released,(unsigned long long)uploaded,(unsigned long long)downloaded,validate_s,sort_s,expand_s,copy_s,elapsed(begin));fflush(stderr);
 if(status==0){*output=result.out;result.detach();}return status;
}
#endif
