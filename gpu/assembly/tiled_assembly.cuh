#ifndef CCX_TILED_ASSEMBLY_CUH
#define CCX_TILED_ASSEMBLY_CUH
#include <windows.h>
#include <cstdlib>
#include <climits>
namespace {
static uint64_t cap_env(const char* name,uint64_t def){
 const char* s=getenv(name);if(!s||!*s)return def;char* end=nullptr;
 const unsigned long long v=strtoull(s,&end,10);
 if(*s=='-'||end==s||*end)throw std::runtime_error("Invalid memory budget environment");return uint64_t(v);
}
static bool tiled_enabled(){const char*s=getenv("CCX_MEMORY_TILED_ASSEMBLY");return s&&!strcmp(s,"1");}
struct TiledPinnedPool {
 unsigned char* p=nullptr;size_t bytes=0;uint64_t allocations=0;
 void ensure(size_t need){if(bytes>=need)return;release();checked(cudaHostAlloc((void**)&p,need,cudaHostAllocDefault),"pinned staging allocation");bytes=need;++allocations;}
 void release(){if(p){checked(cudaFreeHost(p),"pinned staging release");p=nullptr;bytes=0;}}
};
TiledPinnedPool tiled_pool;
struct TiledStats{uint64_t budget=0,device_peak=0,pinned=0,host_shadow=0,element_evaluations=0,tiles=0,batches=0,h2d=0,d2h=0;double elapsed=0,kernel=0;};
TiledStats tiled_last;
struct TiledArena{
 unsigned char*d=nullptr;cudaStream_t stream=nullptr;cudaEvent_t a=nullptr,b=nullptr;
 ~TiledArena(){if(stream)cudaStreamSynchronize(stream);if(d)cudaFree(d);if(a)cudaEventDestroy(a);if(b)cudaEventDestroy(b);if(stream)cudaStreamDestroy(stream);}
};
// Each thread owns one (output slot, original CPU worker). Resuming its FP64
// sum across batches preserves the reference order; final worker order is fixed.
__global__ void tiled_partial_kernel(const double* ke,const uint32_t* ptr,const uint32_t* refs,
 const uint32_t* owner,int workers,int slots,double* partial){
 int i=blockIdx.x*blockDim.x+threadIdx.x;if(i>=slots*workers)return;
 int slot=i/workers,worker=i%workers;double value=partial[i];
 for(uint32_t r=ptr[slot];r<ptr[slot+1];++r){uint32_t ref=refs[r],ix=ref&0x7fffffffU;
  if(owner[ix/465U]!=(uint32_t)worker)continue;
  double term=ke[ix];if(ref&0x80000000U)term=__dmul_rn(term,2.0);
  value=__dadd_rn(value,term);
 }partial[i]=value;
}
__global__ void tiled_finish_kernel(const double* partial,int workers,int slots,double*out,int*bad){
 int s=blockIdx.x*blockDim.x+threadIdx.x;if(s>=slots)return;
 double v=partial[size_t(s)*workers];for(int w=1;w<workers;++w)v=__dadd_rn(v,partial[size_t(s)*workers+w]);
 out[s]=v;if(!isfinite(v))atomicExch(bad,1);
}
static int tiled_assemble(int ne,const double*co,const double*u,const double*stress,const double*young,
 const double*poisson,const int*nlgeom,int*status,int neq,int nz,int workers,const uint32_t*ptr,
 const uint32_t*refs,const uint32_t*owner,uint64_t nref,uint64_t revision,int allow_reuse,double*ad,double*au){
 const auto start=std::chrono::steady_clock::now();tiled_last=TiledStats{};
 auto finish=[&](int code,const char* why){tiled_last.elapsed=std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count();
 fprintf(stderr,"[CCX-elements] operation=tiled_assembly result=%d reason=%s elements=%d slots=%llu refs=%llu budget_bytes=%llu peak_device_bytes=%llu pinned_bytes=%llu host_shadow_bytes=%llu tiles=%llu batches=%llu evaluated_elements=%llu upload_bytes=%llu download_bytes=%llu kernel_seconds=%.9f total_seconds=%.9f\n",code,why,ne,(unsigned long long)(uint64_t(neq)+nz),(unsigned long long)nref,(unsigned long long)tiled_last.budget,(unsigned long long)tiled_last.device_peak,(unsigned long long)tiled_last.pinned,(unsigned long long)tiled_last.host_shadow,(unsigned long long)tiled_last.tiles,(unsigned long long)tiled_last.batches,(unsigned long long)tiled_last.element_evaluations,(unsigned long long)tiled_last.h2d,(unsigned long long)tiled_last.d2h,tiled_last.kernel,tiled_last.elapsed);fflush(stderr);return code;};
 try{
 if(ne<=0||neq<0||nz<0||workers<=0||workers>256||!co||!u||!stress||!young||!poisson||!nlgeom||!status||!ptr||!owner||(nref&&!refs)||(neq&&!ad)||(nz&&!au)||nref>UINT32_MAX||uint64_t(ne)*465>0x80000000ULL)return finish(1,"invalid_arguments_or_index_limit");
 const uint64_t slots=uint64_t(neq)+nz;if(!slots||slots>INT_MAX)return finish(1,"slot_index_limit");
 AssemblyKey key{ne,neq,nz,workers,nref,revision};
 if(!assembly_mapping_valid(key,size_t(slots),ptr,refs,owner))return finish(1,"invalid_mapping");
 assembly_device.guard_device();
 if(assembly_release())return finish(-2,"legacy_release_failed");
 size_t free=0,total=0;checked(cudaMemGetInfo(&free,&total),"tiled available memory");
 const uint64_t reserve=cap_env("CCX_MEMORY_DEVICE_RESERVE_BYTES",1ULL<<30),requested=cap_env("CCX_MEMORY_WORKSPACE_BYTES",256ULL<<20);
 if(free<=reserve||requested<65536)return finish(1,"device_budget_too_small");
 const uint64_t budget=std::min<uint64_t>(requested,free-reserve);tiled_last.budget=budget;
 const uint64_t slotcap=std::min<uint64_t>(slots,std::min<uint64_t>(131072,std::max<uint64_t>(1,budget/(uint64_t(workers)*8+16)/8)));
 const uint64_t slotbytes=slotcap*uint64_t(workers)*8+slotcap*8+(slotcap+1)*4+4;
 if(budget<=slotbytes+8192)return finish(1,"minimum_device_budget");
 const uint64_t room=budget-slotbytes;
 const uint64_t ecap=std::max<uint64_t>(1,std::min<uint64_t>(ne,(room*3/4)/4468));
 const uint64_t rcap=std::max<uint64_t>(1,std::min<uint64_t>(std::max<uint64_t>(nref,1),(room-ecap*4468)/4));
 const uint64_t allocated=ecap*4468+rcap*4+slotbytes;
 if(allocated>budget||ecap*465>0x7fffffffU)return finish(1,"derived_budget_invalid");
 MEMORYSTATUSEX ms{};ms.dwLength=sizeof(ms);if(!GlobalMemoryStatusEx(&ms))return finish(1,"host_memory_query");
 const uint64_t shadowbytes=slots*8+uint64_t(ne)*4+ecap*4;
 const uint64_t pinnedbytes=ecap*748+rcap*4+(slotcap+1)*4+slotcap*8+16;
 const uint64_t hostreserve=cap_env("CCX_MEMORY_HOST_RESERVE_BYTES",6ULL<<30);
 if(ms.ullAvailPhys<hostreserve||shadowbytes+pinnedbytes>ms.ullAvailPhys-hostreserve)return finish(1,"host_memory_reserve");
 std::vector<double> shadow(size_t(slots),0);std::vector<int> remap(size_t(ne),-1),ids;ids.reserve(size_t(ecap));
 tiled_last.host_shadow=shadowbytes;tiled_pool.ensure(size_t(pinnedbytes));tiled_last.pinned=tiled_pool.bytes;
 TiledArena arena;checked(cudaMalloc((void**)&arena.d,size_t(allocated)),"tiled device workspace");tiled_last.device_peak=allocated;
 checked(cudaStreamCreateWithFlags(&arena.stream,cudaStreamNonBlocking),"tiled stream");checked(cudaEventCreate(&arena.a),"tiled timer");checked(cudaEventCreate(&arena.b),"tiled timer");
 double* d=(double*)arena.d;double*dx=d;d+=ecap*30;double*du=d;d+=ecap*30;double*ds=d;d+=ecap*24;double*dE=d;d+=ecap*4;double*dnu=d;d+=ecap*4;double*dke=d;d+=ecap*465;double*dpart=d;d+=slotcap*workers;double*dout=d;d+=slotcap;
 uint32_t*q=(uint32_t*)d;int*dnl=(int*)q;q+=ecap;int*dstatus=(int*)q;q+=ecap;uint32_t*downer=q;q+=ecap;uint32_t*drefs=q;q+=rcap;uint32_t*dptr=q;q+=slotcap+1;int*dbad=(int*)q;
 double*h=(double*)tiled_pool.p;double*hx=h;h+=ecap*30;double*hu=h;h+=ecap*30;double*hs=h;h+=ecap*24;double*hE=h;h+=ecap*4;double*hnu=h;h+=ecap*4;double*hout=h;h+=slotcap;
 uint32_t*iq=(uint32_t*)h;int*hnl=(int*)iq;iq+=ecap;uint32_t*howner=iq;iq+=ecap;int*hstatus=(int*)iq;iq+=ecap;uint32_t*hrefs=iq;iq+=rcap;uint32_t*hptr=iq;iq+=slotcap+1;int*hbad=(int*)iq;
 auto upload=[&](void*dst,const void*src,size_t bytes){checked(cudaMemcpyAsync(dst,src,bytes,cudaMemcpyHostToDevice,arena.stream),"tiled upload");tiled_last.h2d+=bytes;};
 auto eval=[&](){size_t en=ids.size();for(size_t j=0;j<en;++j){size_t e=ids[j];memcpy(hx+j*30,co+e*30,240);memcpy(hu+j*30,u+e*30,240);memcpy(hs+j*24,stress+e*24,192);memcpy(hE+j*4,young+e*4,32);memcpy(hnu+j*4,poisson+e*4,32);hnl[j]=nlgeom[e];howner[j]=owner[e];}
 upload(dx,hx,en*240);upload(du,hu,en*240);upload(ds,hs,en*192);upload(dE,hE,en*32);upload(dnu,hnu,en*32);upload(dnl,hnl,en*4);upload(downer,howner,en*4);
 checked(cudaEventRecord(arena.a,arena.stream),"tiled Ke timer start");ccx_c3d10_stiffness_kernel<<<unsigned(en),128,0,arena.stream>>>(dx,du,ds,dE,dnu,dnl,dke,dstatus,en);checked(cudaGetLastError(),"tiled Ke launch");checked(cudaEventRecord(arena.b,arena.stream),"tiled Ke timer stop");
 checked(cudaMemcpyAsync(hstatus,dstatus,en*4,cudaMemcpyDeviceToHost,arena.stream),"tiled status");tiled_last.d2h+=en*4;checked(cudaStreamSynchronize(arena.stream),"tiled status ready");float timing=0;checked(cudaEventElapsedTime(&timing,arena.a,arena.b),"tiled Ke elapsed");tiled_last.kernel+=timing*.001;tiled_last.element_evaluations+=en;
 bool valid=true;for(size_t j=0;j<en;++j){status[ids[j]]=hstatus[j];if(hstatus[j])valid=false;}return valid;};
 // Validate every element, including elements with no matrix references. No
 // externally visible ad/au output is committed until every tile succeeds.
 for(int first=0;first<ne;){ids.clear();int last=int(std::min<uint64_t>(ne,uint64_t(first)+ecap));for(int e=first;e<last;++e)ids.push_back(e);if(!eval())return finish(1,"element_status");first=last;}
 for(uint64_t first=0;first<slots;first+=slotcap){int count=int(std::min<uint64_t>(slotcap,slots-first));++tiled_last.tiles;
 checked(cudaMemsetAsync(dpart,0,size_t(count)*workers*8,arena.stream),"tiled partial clear");uint64_t cur=ptr[first],end=ptr[first+count];int curslot=0;
 while(cur<end){ids.clear();std::fill_n(hptr,count+1,0);uint64_t nr=0;
  while(cur<end&&nr<rcap){while(curslot+1<count&&cur>=ptr[first+curslot+1])++curslot;uint32_t ref=refs[cur],ix=ref&0x7fffffffU;int ge=int(ix/465U),le=remap[ge];
   if(le<0){if(ids.size()>=ecap)break;le=int(ids.size());ids.push_back(ge);remap[ge]=le;}
   hrefs[nr++]=(uint32_t(le)*465+ix%465U)|(ref&0x80000000U);++hptr[curslot+1];++cur;
  }
  if(!nr)return finish(-2,"nonprogressing_reference_batch");for(int s=0;s<count;++s)hptr[s+1]+=hptr[s];
  if(!eval())return finish(1,"element_status_on_recompute");
  upload(dptr,hptr,size_t(count+1)*4);upload(drefs,hrefs,size_t(nr)*4);
  checked(cudaEventRecord(arena.a,arena.stream),"tiled sum timer start");tiled_partial_kernel<<<(count*workers+127)/128,128,0,arena.stream>>>(dke,dptr,drefs,downer,workers,count,dpart);checked(cudaGetLastError(),"tiled sum launch");checked(cudaEventRecord(arena.b,arena.stream),"tiled sum timer stop");checked(cudaStreamSynchronize(arena.stream),"tiled sum ready");float timing=0;checked(cudaEventElapsedTime(&timing,arena.a,arena.b),"tiled sum elapsed");tiled_last.kernel+=timing*.001;
  for(int ge:ids)remap[ge]=-1;++tiled_last.batches;
 }
 checked(cudaMemsetAsync(dbad,0,4,arena.stream),"tiled bad clear");tiled_finish_kernel<<<(count+127)/128,128,0,arena.stream>>>(dpart,workers,count,dout,dbad);checked(cudaGetLastError(),"tiled finish launch");
 checked(cudaMemcpyAsync(hout,dout,size_t(count)*8,cudaMemcpyDeviceToHost,arena.stream),"tiled output transfer");checked(cudaMemcpyAsync(hbad,dbad,4,cudaMemcpyDeviceToHost,arena.stream),"tiled bad transfer");tiled_last.d2h+=size_t(count)*8+4;checked(cudaStreamSynchronize(arena.stream),"tiled output ready");if(*hbad)return finish(1,"nonfinite_aggregate");memcpy(shadow.data()+first,hout,size_t(count)*8);
 }
 if(neq)memcpy(ad,shadow.data(),size_t(neq)*8);if(nz)memcpy(au,shadow.data()+neq,size_t(nz)*8);
 return finish(0,"computed_order_preserved");
 }catch(const CcxCudaError&e){if(e.code==cudaErrorMemoryAllocation){(void)cudaGetLastError();return finish(1,"cuda_allocation");}fprintf(stderr,"TILED FATAL: %s\n",e.what());return finish(-2,"cuda_failure");}
 catch(const std::bad_alloc&){return finish(1,"host_allocation");}
 catch(const std::exception&e){fprintf(stderr,"TILED ERROR: %s\n",e.what());return finish(-2,"backend_failure");}
}
}
extern "C" __declspec(dllexport) int __cdecl ccx_elements_assemble_v1(
 int ne,const double*co,const double*u,const double*stress,const double*young,const double*poisson,
 const int*nlgeom,int*status,int neq,int nz,int workers,const uint32_t*ptr,const uint32_t*refs,
 const uint32_t*owner,uint64_t nref,uint64_t revision,int allow_reuse,double*ad,double*au){
 if(!tiled_enabled())return ccx_elements_assemble_legacy_v1(ne,co,u,stress,young,poisson,nlgeom,status,neq,nz,workers,ptr,refs,owner,nref,revision,allow_reuse,ad,au);
 // Keep the old fast path when its complete arena fits the shared workspace
 // allowance. The native opt-in means capacity-adaptive, not always tiled.
 try {
  size_t free=0,total=0;const uint64_t reserve=cap_env("CCX_MEMORY_DEVICE_RESERVE_BYTES",1ULL<<30);
  const uint64_t budget=cap_env("CCX_MEMORY_WORKSPACE_BYTES",256ULL<<20);
  const uint64_t slots=(neq>=0&&nz>=0)?uint64_t(neq)+nz:0;
  const uint64_t full=(uint64_t(ne>0?ne:0)*557+slots)*8+(uint64_t(ne>0?ne:0)*3+slots+1+nref+1)*4;
  if(ne>0&&uint64_t(ne)*465<=0x80000000ULL&&nref<=UINT32_MAX&&slots&&slots<=INT_MAX&&full<=budget&&full<=(6ULL<<30)&&cudaSetDevice(0)==cudaSuccess&&cudaMemGetInfo(&free,&total)==cudaSuccess&&uint64_t(free)>=full+reserve)
   return ccx_elements_assemble_legacy_v1(ne,co,u,stress,young,poisson,nlgeom,status,neq,nz,workers,ptr,refs,owner,nref,revision,allow_reuse,ad,au);
 }catch(const std::exception&e){fprintf(stderr,"Invalid adaptive assembly budget: %s\n",e.what());return -2;}
 std::lock_guard<std::mutex>guard(element_mutex);return tiled_assemble(ne,co,u,stress,young,poisson,nlgeom,status,neq,nz,workers,ptr,refs,owner,nref,revision,allow_reuse,ad,au);
}
extern "C" __declspec(dllexport) int __cdecl ccx_elements_tiled_release_v1(){std::lock_guard<std::mutex>guard(element_mutex);try{tiled_pool.release();return assembly_release();}catch(...){return -2;}}
// Capability only: no CUDA initialization. Native callers may bypass the old
// single-arena GPU capacity preflight only after this opt-in handshake.
extern "C" __declspec(dllexport) int __cdecl ccx_elements_assembly_tiled_capability_v1(){return tiled_enabled()?1:0;}
#endif
