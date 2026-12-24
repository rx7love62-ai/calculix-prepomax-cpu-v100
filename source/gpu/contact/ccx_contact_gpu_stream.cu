// Isolated v24 capacity candidate. Original packet math and V1 ABI preserved.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "ccx_contact_gpu_v1.cu"
#include <memory>
#include <mutex>
#include <cstdlib>

namespace {
uint64_t env_bytes(const char* key,uint64_t fallback){const char*p=std::getenv(key);if(!p||!*p)return fallback;char*e=nullptr;unsigned long long v=std::strtoull(p,&e,10);if(e==p||*e)throw Decline{CCX_CONTACT_GPU_SCOPE};return v;}
struct PinBlock {void*p;size_t n;};
// Small, bounded cache across sequential sessions; no borrowed caller storage.
struct PinCache {std::mutex mutex;std::vector<PinBlock> free;uint64_t bytes=0;
 ~PinCache(){for(auto b:free)cudaFreeHost(b.p);}
};
PinCache pins;
void* get_pin(size_t bytes,uint64_t& reused){std::lock_guard<std::mutex>g(pins.mutex);
 for(size_t i=0;i<pins.free.size();++i)if(pins.free[i].n==bytes){void*p=pins.free[i].p;pins.free.erase(pins.free.begin()+i);pins.bytes-=bytes;reused+=bytes;return p;}
 void*p=nullptr;cuda_check(cudaMallocHost(&p,bytes),"capacity_pinned_allocate");return p;
}
bool put_pin(void*p,size_t n){if(!p)return true;std::lock_guard<std::mutex>g(pins.mutex);
 if(n<=64*1024*1024&&pins.bytes+n<=64*1024*1024){try{pins.free.push_back({p,n});pins.bytes+=n;return true;}catch(const std::bad_alloc&){/* Releasing the buffer needs no host allocation. */}}
 return cudaFreeHost(p)==cudaSuccess;
}
__global__ void gather_group_heads(const uint64_t*keys,uint32_t n,uint32_t*heads,uint64_t*outkeys,uint32_t*count){
 for(uint32_t i=blockIdx.x*blockDim.x+threadIdx.x;i<n;i+=gridDim.x*blockDim.x){
  uint64_t k=keys[i];if(k==InvalidKey||(i&&keys[i-1]==k))continue;
  uint32_t at=atomicAdd(count,1);heads[at]=i;outkeys[at]=k;
 }
}
__global__ void reduce_sparse_groups(const uint64_t*keys,const uint32_t*refs,uint32_t entries,
 const uint32_t*heads,uint32_t groups,const CCXContactGpuItemV1*items,const double*initial,double*result,int*error){
 for(uint32_t i=blockIdx.x*blockDim.x+threadIdx.x;i<groups;i+=gridDim.x*blockDim.x){
  uint32_t at=heads[i];uint64_t key=keys[at];double sum=initial[i];
  for(uint32_t k=at;k<entries&&keys[k]==key;++k){uint32_t ref=refs[k];int row=(ref>>6)&63,col=ref&63;const auto&item=items[ref>>12];
   double v=packet_value(item.packet,row,col);if(item.dof[row]==item.dof[col]&&row!=col)v=__dmul_rn(2.0,v);sum=__dadd_rn(sum,v);}
  if(!isfinite(sum)){problem(error,CCX_CONTACT_GPU_NUMERIC);continue;}result[i]=sum;
 }
}
struct CapacityState {
 CCXContactGpuInputV1 input{};HostPlan plan;CCXContactGpuOutputV1 result{};
 std::vector<void*> device;std::vector<PinBlock> pinned;
 cudaStream_t copy=nullptr,compute=nullptr;cudaEvent_t copied[2]{},consumed[2]{};
 CCXContactGpuItemV1 *hi[2]{},*di[2]{};uint32_t *ho[2]{},*dof[2]{};
 uint64_t *keys[2]{},*groupkeys=nullptr;uint32_t *refs[2]{},*heads=nullptr,*groupcount=nullptr;
 int32_t *jq=nullptr,*rows=nullptr,*tiles=nullptr;double*acc=nullptr;int*error=nullptr;void*temp=nullptr;
 uint64_t *hostkeys=nullptr,*hostgroupkeys=nullptr;uint32_t*hostrefs=nullptr;double *seed=nullptr,*answer=nullptr,*dseed=nullptr,*danswer=nullptr;
 std::vector<int32_t> hjq,hrows,htiles;double*private_output=nullptr;
 size_t temp_bytes=0;uint32_t capacity=0,max_entries=0;int sort_bits=32,status=0;bool paged=false;
 uint64_t previous[32]{},calls=0,bytes=0,pin_reused=0,upload_bytes=0,download_bytes=0;uint32_t mask=0;bool seen[32]{};
 Clock::time_point start=Clock::now();
 void* alloc(uint64_t n){if(!n)return nullptr;void*p=nullptr;cuda_check(cudaMalloc(&p,size_t(n)),"capacity_allocate");device.push_back(p);bytes=add_bytes(bytes,n);return p;}
 void* pin(size_t n){void*p=get_pin(n,pin_reused);pinned.push_back({p,n});return p;}
 bool cleanup(){bool ok=true;if(copy&&cudaStreamSynchronize(copy)!=cudaSuccess)ok=false;if(compute&&cudaStreamSynchronize(compute)!=cudaSuccess)ok=false;
  for(auto p:device)if(cudaFree(p)!=cudaSuccess)ok=false;device.clear();
  for(auto b:pinned)if(!put_pin(b.p,b.n))ok=false;pinned.clear();
  for(int i=0;i<2;++i){if(copied[i]&&cudaEventDestroy(copied[i])!=cudaSuccess)ok=false;if(consumed[i]&&cudaEventDestroy(consumed[i])!=cudaSuccess)ok=false;}
  if(copy&&cudaStreamDestroy(copy)!=cudaSuccess)ok=false;if(compute&&cudaStreamDestroy(compute)!=cudaSuccess)ok=false;copy=compute=nullptr;
  if(private_output){input.release(input.allocator_context,private_output);private_output=nullptr;}
  return ok;
 }
 uint64_t index(uint64_t key)const {uint32_t worker=uint32_t(key>>32),slot=uint32_t(key);uint32_t local=slot<input.neq?slot:slot-input.neq;
  uint64_t tile=(slot<input.neq?0:plan.diag_tiles)+(local>>8);if(worker>=input.workers||tile>=htiles.size()||htiles[tile]<0)throw Decline{CCX_CONTACT_GPU_STRUCTURE};
  uint64_t k=uint64_t(worker)*plan.stride+uint64_t(htiles[tile])*256+(local&255);if(k>=plan.output_bytes/8)throw Decline{CCX_CONTACT_GPU_STRUCTURE};return k;
 }
};
int decline(CapacityState*s,int code){if(s&&(!s->status||code<0))s->status=code;return s?s->status:code;}
void validate_host_csc(const CCXContactGpuInputV1&a){for(uint32_t col=0;col<a.neq;++col){int lo=a.jq[col],hi=a.jq[col+1];if(lo<1||hi<lo||uint64_t(hi)>a.irow_count+1)throw Decline{CCX_CONTACT_GPU_STRUCTURE};int prev=int(col)+1;for(int k=lo-1;k<hi-1;++k){int row=a.irow[k];if(row<=prev||row>int(a.neq))throw Decline{CCX_CONTACT_GPU_STRUCTURE};prev=row;}}}
uint64_t plan_peak(CapacityState&s,uint32_t capacity,bool paged,uint64_t persistent){
 s.max_entries=capacity*2304u;s.temp_bytes=0;cub::DoubleBuffer<uint64_t>k(nullptr,nullptr);cub::DoubleBuffer<uint32_t>r(nullptr,nullptr);
 cuda_check(cub::DeviceRadixSort::SortPairs(nullptr,s.temp_bytes,k,r,int(s.max_entries),0,s.sort_bits,s.compute),"capacity_sort_size");
 uint64_t peak=paged?8:persistent;peak=add_bytes(peak,mul_bytes(2*uint64_t(capacity),sizeof(CCXContactGpuItemV1)));
 peak=add_bytes(peak,mul_bytes(2*(uint64_t(capacity)+1),4));peak=add_bytes(peak,mul_bytes(s.max_entries,paged?52:24));return add_bytes(peak,s.temp_bytes);
}
void prepare_host_keys(CapacityState&s,const CCXContactGpuItemV1*items,uint32_t count,const uint32_t*off){
 const auto&a=s.input;for(uint32_t p=0;p<count;++p){const auto&x=items[p];int nd=3*(x.packet.nm+x.packet.ns);
  for(int j=0;j<nd;++j)for(int l=0;l<nd;++l){uint32_t at=off[p]+j*nd+l;s.hostkeys[at]=InvalidKey;s.hostrefs[at]=0;int da=x.dof[j],db=x.dof[l];if(da<=0||db<=0)continue;
   uint32_t slot;if(da==db)slot=uint32_t(da-1);else{int col=std::min(da,db),row=std::max(da,db);auto begin=s.hrows.begin()+s.hjq[col-1]-1,end=s.hrows.begin()+s.hjq[col]-1;auto found=std::lower_bound(begin,end,row);if(found==end||*found!=row)throw Decline{CCX_CONTACT_GPU_STRUCTURE};slot=a.neq+uint32_t(found-s.hrows.begin())+(da<db?a.upper_offset:0);}
   uint64_t key=(uint64_t(x.worker)<<32)|slot;s.index(key);s.hostkeys[at]=key;s.hostrefs[at]=(p<<12)|(uint32_t(j)<<6)|uint32_t(l);
  }
 }
}
void submit(CapacityState&s,const CCXContactGpuItemV1*items,uint32_t count){
 int slot=int(s.calls%2);if(s.calls>=2){cuda_check(cudaEventSynchronize(s.copied[slot]),"capacity_host_lifetime");cuda_check(cudaEventSynchronize(s.consumed[slot]),"capacity_device_lifetime");}
 memcpy(s.hi[slot],items,size_t(count)*sizeof(*items));s.ho[slot][0]=0;
 for(uint32_t i=0;i<count;++i){uint32_t nd=3*(items[i].packet.nm+items[i].packet.ns);s.ho[slot][i+1]=s.ho[slot][i]+nd*nd;}
 uint32_t entries=s.ho[slot][count];auto upload=Clock::now();
 cuda_check(cudaMemcpyAsync(s.di[slot],s.hi[slot],size_t(count)*sizeof(*items),cudaMemcpyHostToDevice,s.copy),"capacity_items");
 cuda_check(cudaMemcpyAsync(s.dof[slot],s.ho[slot],(size_t(count)+1)*4,cudaMemcpyHostToDevice,s.copy),"capacity_offsets");
 s.upload_bytes+=size_t(count)*sizeof(*items)+(size_t(count)+1)*4;
 cuda_check(cudaEventRecord(s.copied[slot],s.copy),"capacity_copy_done");cuda_check(cudaStreamWaitEvent(s.compute,s.copied[slot]),"capacity_ready");
 auto&a=s.input;auto&p=s.plan;
 if(s.paged){prepare_host_keys(s,items,count,s.ho[slot]);cuda_check(cudaMemcpyAsync(s.keys[0],s.hostkeys,size_t(entries)*8,cudaMemcpyHostToDevice,s.compute),"capacity_keys");cuda_check(cudaMemcpyAsync(s.refs[0],s.hostrefs,size_t(entries)*4,cudaMemcpyHostToDevice,s.compute),"capacity_refs");s.upload_bytes+=uint64_t(entries)*12;}
 else{generate_records<<<count,128,0,s.compute>>>(s.di[slot],s.dof[slot],count,a.neq,a.upper_offset,p.diag_tiles,s.jq,s.rows,s.tiles,s.keys[0],s.refs[0],s.error);cuda_check(cudaPeekAtLastError(),"capacity_generate");}
 s.result.stats.upload_seconds+=seconds(upload);cub::DoubleBuffer<uint64_t>keys(s.keys[0],s.keys[1]);cub::DoubleBuffer<uint32_t>refs(s.refs[0],s.refs[1]);size_t available=s.temp_bytes;
 cuda_check(cub::DeviceRadixSort::SortPairs(s.temp,available,keys,refs,int(entries),0,s.sort_bits,s.compute),"capacity_sort");
 if(!s.paged){ordered_groups<<<std::min(uint32_t(65535),(entries+127)/128),128,0,s.compute>>>(keys.Current(),refs.Current(),entries,s.di[slot],a.neq,p.diag_tiles,s.tiles,p.stride,s.acc,s.error);cuda_check(cudaPeekAtLastError(),"capacity_accumulate");}
 else{
  cuda_check(cudaMemsetAsync(s.groupcount,0,4,s.compute),"capacity_zero_groups");gather_group_heads<<<std::min(uint32_t(4096),(entries+127)/128),128,0,s.compute>>>(keys.Current(),entries,s.heads,s.groupkeys,s.groupcount);cuda_check(cudaPeekAtLastError(),"capacity_group_heads");
  uint32_t groups=0;cuda_check(cudaMemcpyAsync(&groups,s.groupcount,4,cudaMemcpyDeviceToHost,s.compute),"capacity_groupcount");cuda_check(cudaStreamSynchronize(s.compute),"capacity_groupcount_sync");if(groups>entries)throw Decline{CCX_CONTACT_GPU_FATAL};s.download_bytes+=4;
  if(groups){auto down=Clock::now();cuda_check(cudaMemcpyAsync(s.hostgroupkeys,s.groupkeys,size_t(groups)*8,cudaMemcpyDeviceToHost,s.compute),"capacity_groupkeys");cuda_check(cudaStreamSynchronize(s.compute),"capacity_groupkeys_sync");s.download_bytes+=uint64_t(groups)*8;s.result.stats.download_seconds+=seconds(down);
   for(uint32_t i=0;i<groups;++i)s.seed[i]=s.private_output[s.index(s.hostgroupkeys[i])];
   cuda_check(cudaMemcpyAsync(s.dseed,s.seed,size_t(groups)*8,cudaMemcpyHostToDevice,s.compute),"capacity_seed");s.upload_bytes+=uint64_t(groups)*8;
   reduce_sparse_groups<<<std::min(uint32_t(4096),(groups+127)/128),128,0,s.compute>>>(keys.Current(),refs.Current(),entries,s.heads,groups,s.di[slot],s.dseed,s.danswer,s.error);cuda_check(cudaPeekAtLastError(),"capacity_sparse_reduce");
   int err=0;cuda_check(cudaMemcpyAsync(&err,s.error,4,cudaMemcpyDeviceToHost,s.compute),"capacity_sparse_error");cuda_check(cudaMemcpyAsync(s.answer,s.danswer,size_t(groups)*8,cudaMemcpyDeviceToHost,s.compute),"capacity_answer");cuda_check(cudaStreamSynchronize(s.compute),"capacity_sparse_sync");if(err)throw Decline{err};s.download_bytes+=uint64_t(groups)*8+4;
   // Assign finished values. Never add separately rounded chunk subtotals.
   for(uint32_t i=0;i<groups;++i)s.private_output[s.index(s.hostgroupkeys[i])]=s.answer[i];
  }
 }
 cuda_check(cudaEventRecord(s.consumed[slot],s.compute),"capacity_consumed");++s.calls;++s.result.stats.chunks;s.result.stats.entries+=entries;
}
}

extern "C" __declspec(dllexport) int CCX_CONTACT_CALL ccx_contact_gpu_stream_begin(const CCXContactGpuInputV1*in,void**handle){
 if(!in||!handle||*handle)return CCX_CONTACT_GPU_SCOPE;std::unique_ptr<CapacityState>s;int status=0;
 try{if(in->item_count||in->items)throw Decline{CCX_CONTACT_GPU_SCOPE};s.reset(new CapacityState);s->device.reserve(28);s->pinned.reserve(9);s->input=*in;s->plan=preflight(*in,true);auto&a=s->input;auto&p=s->plan;validate_host_csc(a);
  s->result.values_per_worker=p.stride;s->result.stats.output_bytes=p.output_bytes;s->result.stats.cpu_preflight_seconds=seconds(s->start);
  int count=0;cudaError_t e=cudaGetDeviceCount(&count);if(e==cudaErrorNoDevice||e==cudaErrorInsufficientDriver)throw Decline{CCX_CONTACT_GPU_UNAVAILABLE};cuda_check(e,"capacity_device_count");if(count!=1)throw Decline{CCX_CONTACT_GPU_UNAVAILABLE};cuda_check(cudaSetDevice(0),"capacity_device");
  cudaDeviceProp prop{};cuda_check(cudaGetDeviceProperties(&prop,0),"capacity_properties");if(!ppm_v100::supported(prop.name,prop.major,prop.minor))throw Decline{CCX_CONTACT_GPU_UNAVAILABLE};
  cuda_check(cudaStreamCreateWithFlags(&s->copy,cudaStreamNonBlocking),"capacity_copy_stream");cuda_check(cudaStreamCreateWithFlags(&s->compute,cudaStreamNonBlocking),"capacity_compute_stream");
  for(int i=0;i<2;++i){cuda_check(cudaEventCreateWithFlags(&s->copied[i],cudaEventDisableTiming),"capacity_copy_event");cuda_check(cudaEventCreateWithFlags(&s->consumed[i],cudaEventDisableTiming),"capacity_compute_event");}
  size_t free=0,total=0;cuda_check(cudaMemGetInfo(&free,&total),"capacity_meminfo");uint64_t reserve=env_bytes("CCX_MEMORY_DEVICE_RESERVE_BYTES",Reserve);if(free<=reserve)throw Decline{CCX_CONTACT_GPU_CAPACITY};
  uint64_t cap=std::min(HardCap,a.max_device_bytes?a.max_device_bytes:HardCap);cap=std::min(cap,uint64_t(free)-reserve);cap=std::min(cap,env_bytes("CCX_MEMORY_WORKSPACE_BYTES",cap));
  uint64_t persistent=add_bytes(p.output_bytes,mul_bytes(uint64_t(a.neq)+1,4));persistent=add_bytes(persistent,mul_bytes(p.used,4));persistent=add_bytes(persistent,mul_bytes(a.tile_count,4));persistent=add_bytes(persistent,4);
  s->capacity=std::min(a.chunk_packets?a.chunk_packets:4096u,UINT32_C(1)<<19);for(uint32_t w=a.workers-1;w;w>>=1)++s->sort_bits;
  s->paged=env_bytes("CCX_CONTACT_CAPACITY_FORCE_PAGED",0)!=0;uint64_t peak=0;
  if(!s->paged){for(;;){peak=plan_peak(*s,s->capacity,false,persistent);if(peak<=cap)break;if(s->capacity==1){s->paged=true;break;}s->capacity=(s->capacity+1)/2;}}
  if(s->paged){s->capacity=std::min(a.chunk_packets?a.chunk_packets:4096u,UINT32_C(1)<<19);for(;;){peak=plan_peak(*s,s->capacity,true,0);if(peak<=cap)break;if(s->capacity==1)throw Decline{CCX_CONTACT_GPU_CAPACITY};s->capacity=(s->capacity+1)/2;}}
  // Count the eventual private host output and every pinned staging buffer.
  uint64_t host_need=add_bytes(p.output_bytes,mul_bytes(2*uint64_t(s->capacity),sizeof(CCXContactGpuItemV1)));
  host_need=add_bytes(host_need,mul_bytes(2*(uint64_t(s->capacity)+1),4));
  if(s->paged){host_need=add_bytes(host_need,mul_bytes(uint64_t(a.neq)+1+p.used+a.tile_count,4));host_need=add_bytes(host_need,mul_bytes(s->max_entries,36));}
  MEMORYSTATUSEX m{};m.dwLength=sizeof(m);if(!GlobalMemoryStatusEx(&m))throw Decline{CCX_CONTACT_GPU_CAPACITY};uint64_t host_reserve=env_bytes("CCX_MEMORY_HOST_RESERVE_BYTES",6*GiB);if(m.ullAvailPhys<host_reserve||host_need>m.ullAvailPhys-host_reserve)throw Decline{CCX_CONTACT_GPU_CAPACITY};
  // Every dense host output remains private and never invokes history code.
  if(s->paged){
   s->hjq.assign(a.jq,a.jq+size_t(a.neq)+1);if(p.used)s->hrows.assign(a.irow,a.irow+size_t(p.used));s->htiles.assign(a.tile_to_compact,a.tile_to_compact+size_t(a.tile_count));
   if(p.output_bytes){s->private_output=(double*)a.alloc(a.allocator_context,size_t(p.output_bytes));if(!s->private_output)throw Decline{CCX_CONTACT_GPU_ALLOCATION};memset(s->private_output,0,size_t(p.output_bytes));}
  }else{s->jq=(int32_t*)s->alloc((uint64_t(a.neq)+1)*4);s->rows=(int32_t*)s->alloc(p.used*4);s->tiles=(int32_t*)s->alloc(a.tile_count*4);s->acc=(double*)s->alloc(p.output_bytes);}
  s->error=(int*)s->alloc(4);for(int i=0;i<2;++i){s->di[i]=(CCXContactGpuItemV1*)s->alloc(uint64_t(s->capacity)*sizeof(CCXContactGpuItemV1));s->dof[i]=(uint32_t*)s->alloc((uint64_t(s->capacity)+1)*4);s->hi[i]=(CCXContactGpuItemV1*)s->pin(size_t(s->capacity)*sizeof(CCXContactGpuItemV1));s->ho[i]=(uint32_t*)s->pin((size_t(s->capacity)+1)*4);s->keys[i]=(uint64_t*)s->alloc(uint64_t(s->max_entries)*8);s->refs[i]=(uint32_t*)s->alloc(uint64_t(s->max_entries)*4);}
  s->temp=s->alloc(s->temp_bytes);
  if(s->paged){s->groupcount=(uint32_t*)s->alloc(4);s->heads=(uint32_t*)s->alloc(uint64_t(s->max_entries)*4);s->groupkeys=(uint64_t*)s->alloc(uint64_t(s->max_entries)*8);s->dseed=(double*)s->alloc(uint64_t(s->max_entries)*8);s->danswer=(double*)s->alloc(uint64_t(s->max_entries)*8);s->hostkeys=(uint64_t*)s->pin(size_t(s->max_entries)*8);s->hostrefs=(uint32_t*)s->pin(size_t(s->max_entries)*4);s->hostgroupkeys=(uint64_t*)s->pin(size_t(s->max_entries)*8);s->seed=(double*)s->pin(size_t(s->max_entries)*8);s->answer=(double*)s->pin(size_t(s->max_entries)*8);}
  if(s->bytes!=peak)throw Decline{CCX_CONTACT_GPU_FATAL};s->result.stats.device_peak_bytes=s->bytes;s->result.stats.selected_chunk_packets=s->capacity;s->result.stats.reserved=s->paged?1:0;
  cuda_check(cudaMemsetAsync(s->error,0,4,s->compute),"capacity_zero_error");
  if(!s->paged){cuda_check(cudaMemcpyAsync(s->jq,a.jq,(size_t(a.neq)+1)*4,cudaMemcpyHostToDevice,s->compute),"capacity_jq");if(p.used)cuda_check(cudaMemcpyAsync(s->rows,a.irow,size_t(p.used)*4,cudaMemcpyHostToDevice,s->compute),"capacity_rows");if(a.tile_count)cuda_check(cudaMemcpyAsync(s->tiles,a.tile_to_compact,size_t(a.tile_count)*4,cudaMemcpyHostToDevice,s->compute),"capacity_tiles");if(p.output_bytes)cuda_check(cudaMemsetAsync(s->acc,0,size_t(p.output_bytes),s->compute),"capacity_zero_output");s->upload_bytes=(uint64_t(a.neq)+1+p.used+a.tile_count)*4;}
  cuda_check(cudaStreamSynchronize(s->compute),"capacity_begin_sync");s->input.jq=nullptr;s->input.irow=nullptr;s->input.tile_to_compact=nullptr;
  std::fprintf(stderr,"[CCX-contact-capacity] begin mode=%s cap=%llu peak=%llu chunk=%u output=%llu pinned_reused=%llu\n",s->paged?"sparse-host-output":"resident",(unsigned long long)cap,(unsigned long long)s->bytes,s->capacity,(unsigned long long)p.output_bytes,(unsigned long long)s->pin_reused);
  *handle=s.release();return 0;
 }catch(const Decline&e){status=e.code;}catch(const std::bad_alloc&){status=CCX_CONTACT_GPU_ALLOCATION;}catch(...){status=CCX_CONTACT_GPU_FATAL;}
 if(s&&!s->cleanup())status=CCX_CONTACT_GPU_FATAL;return status;
}
extern "C" __declspec(dllexport) int CCX_CONTACT_CALL ccx_contact_gpu_stream_append(void*handle,const CCXContactGpuItemV1*items,uint32_t count){
 auto*s=(CapacityState*)handle;if(!s)return CCX_CONTACT_GPU_SCOPE;if(s->status)return s->status;
 try{if(!items||!count||count>(1u<<20))throw Decline{CCX_CONTACT_GPU_SCOPE};auto pre=Clock::now();uint64_t previous[32];bool seen[32];std::copy_n(s->previous,32,previous);std::copy_n(s->seen,32,seen);uint32_t mask=s->mask;
  for(uint32_t i=0;i<count;++i){const auto&x=items[i];const auto&q=x.packet;if(q.abi_version!=1||!face_nodes(q.nm)||!face_nodes(q.ns)||(q.flags&~uint32_t(CCX_CONTACT_PACKET_SYMMETRIZE_UPPER))||x.reserved||x.worker>=s->input.workers)throw Decline{CCX_CONTACT_GPU_SCOPE};if(seen[x.worker]&&x.ordinal<=previous[x.worker])throw Decline{CCX_CONTACT_GPU_SCOPE};seen[x.worker]=true;previous[x.worker]=x.ordinal;mask|=1u<<x.worker;for(double v:q.core)if(!std::isfinite(v))throw Decline{CCX_CONTACT_GPU_NUMERIC};for(int j=0;j<q.nm;++j)if(!std::isfinite(q.wm[j]))throw Decline{CCX_CONTACT_GPU_NUMERIC};for(int j=0;j<q.ns;++j)if(!std::isfinite(q.ws[j]))throw Decline{CCX_CONTACT_GPU_NUMERIC};for(int j=0;j<3*(q.nm+q.ns);++j)if(x.dof[j]>int(s->input.neq)||(x.dof[j]<0&&x.dof[j]%2))throw Decline{CCX_CONTACT_GPU_SCOPE};}
  s->result.stats.cpu_preflight_seconds+=seconds(pre);
  for(uint32_t begin=0;begin<count;){uint32_t n=std::min(s->capacity,count-begin);submit(*s,items+begin,n);begin+=n;}
  std::copy_n(previous,32,s->previous);std::copy_n(seen,32,s->seen);s->mask=mask;return 0;
 }catch(const Decline&e){return decline(s,e.code);}catch(const std::bad_alloc&){return decline(s,CCX_CONTACT_GPU_ALLOCATION);}catch(...){return decline(s,CCX_CONTACT_GPU_FATAL);}
}
extern "C" __declspec(dllexport) int CCX_CONTACT_CALL ccx_contact_gpu_stream_finish(void*handle,CCXContactGpuOutputV1*out){
 std::unique_ptr<CapacityState>s((CapacityState*)handle);if(!s)return CCX_CONTACT_GPU_SCOPE;int status=s->status;double*hidden=nullptr;
 try{if(!out)throw Decline{CCX_CONTACT_GPU_SCOPE};if(!status){int err=0;cuda_check(cudaMemcpyAsync(&err,s->error,4,cudaMemcpyDeviceToHost,s->compute),"capacity_finish_error");cuda_check(cudaStreamSynchronize(s->compute),"capacity_finish_sync");if(err)throw Decline{err};
  if(s->paged){hidden=s->private_output;s->private_output=nullptr;}else if(s->plan.output_bytes){hidden=(double*)s->input.alloc(s->input.allocator_context,size_t(s->plan.output_bytes));if(!hidden)throw Decline{CCX_CONTACT_GPU_ALLOCATION};auto down=Clock::now();cuda_check(cudaMemcpyAsync(hidden,s->acc,size_t(s->plan.output_bytes),cudaMemcpyDeviceToHost,s->compute),"capacity_final_output");cuda_check(cudaStreamSynchronize(s->compute),"capacity_final_sync");s->download_bytes+=s->plan.output_bytes;s->result.stats.download_seconds+=seconds(down);}
 }}catch(const Decline&e){status=e.code;}catch(const std::bad_alloc&){status=CCX_CONTACT_GPU_ALLOCATION;}catch(...){status=CCX_CONTACT_GPU_FATAL;}
 if(!s->cleanup())status=CCX_CONTACT_GPU_FATAL;if(status){if(hidden)s->input.release(s->input.allocator_context,hidden);return status;}
 s->result.values=hidden;s->result.stats.packet_workers_mask=s->mask;s->result.stats.host_total_seconds=seconds(s->start);*out=s->result;
 std::fprintf(stderr,"[CCX-contact-capacity] finish mode=%s chunks=%u upload_bytes=%llu download_bytes=%llu time=%.9f\n",s->paged?"sparse-host-output":"resident",s->result.stats.chunks,(unsigned long long)s->upload_bytes,(unsigned long long)s->download_bytes,s->result.stats.host_total_seconds);return 0;
}
extern "C" __declspec(dllexport) int CCX_CONTACT_CALL ccx_contact_gpu_stream_abort(void*handle){std::unique_ptr<CapacityState>s((CapacityState*)handle);if(!s)return CCX_CONTACT_GPU_SCOPE;return s->cleanup()?0:CCX_CONTACT_GPU_FATAL;}
extern "C" __declspec(dllexport) int CCX_CONTACT_CALL ccx_contact_gpu_capacity_trim_pinned(){std::lock_guard<std::mutex>g(pins.mutex);bool ok=true;for(auto b:pins.free)if(cudaFreeHost(b.p)!=cudaSuccess)ok=false;pins.free.clear();pins.bytes=0;return ok?0:CCX_CONTACT_GPU_FATAL;}
// Native admission handshake only; this never initializes CUDA.
extern "C" __declspec(dllexport) int CCX_CONTACT_CALL ccx_contact_gpu_capacity_capability_v1(){return 1;}
