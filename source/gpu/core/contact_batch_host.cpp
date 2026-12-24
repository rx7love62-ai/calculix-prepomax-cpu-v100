#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <xmmintrin.h>
#include <cfenv>
#include <algorithm>
#include <array>
#include <chrono>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <fstream>
#include <filesystem>
#include <stdexcept>
#include <vector>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
extern "C" {
#include "source/ccx_phase_profile.h"
void ccx_phase_emit_known_span(const char*,double,double,unsigned long);
}
#include "contact_batch_host.h"
#include "ccx_contact_gpu.h"
#include "contact_capacity_host_policy.h"
#include "contact_scatter.hpp"
namespace {
using Item=CCXContactGpuItemV1;
using GpuFn=int(__cdecl*)(const CCXContactGpuInputV1*,CCXContactGpuOutputV1*);
using BeginFn=int(__cdecl*)(const CCXContactGpuInputV1*,void**);
using AppendFn=int(__cdecl*)(void*,const Item*,uint32_t);
using FinishFn=int(__cdecl*)(void*,CCXContactGpuOutputV1*);
using AbortFn=int(__cdecl*)(void*);
struct StreamFns {BeginFn begin=nullptr;AppendFn append=nullptr;FinishFn finish=nullptr;AbortFn abort=nullptr;bool valid()const{return begin&&append&&finish&&abort;}} stream_fns;
// One CUDA owner consumes immutable COPIES. Original worker history stays alive
// for all-or-nothing CPU replay; later worker fallback cannot invalidate a reader.
struct Pipeline {
 StreamFns api;CCXContactGpuInputV1 input;CCXContactGpuOutputV1 output{};
 std::mutex mutex;std::condition_variable changed;std::deque<std::vector<Item>> queue;
 std::thread thread;std::atomic<int>status{0};bool closed=false;uint32_t chunk;size_t queue_limit;
 uint64_t submitted_packets=0,submitted_chunks=0;double producer_wait_seconds=0;
 Pipeline(StreamFns a,CCXContactGpuInputV1 in,uint32_t n,size_t q):api(a),input(in),chunk(n),queue_limit(q){thread=std::thread([this]{run();});}
 void fail(int code){int old=status.load();while((!old||(old>0&&code<0))&&!status.compare_exchange_weak(old,code)){}changed.notify_all();}
 void run()noexcept{
  void *handle=nullptr;
  try{
   int code=api.begin(&input,&handle);if(code)fail(code);
   for(;;){std::vector<Item> item;
    {std::unique_lock<std::mutex>lock(mutex);changed.wait(lock,[this]{return closed||status.load()||!queue.empty();});
     if(status.load()){queue.clear();break;}if(queue.empty()){if(closed)break;continue;}
     item=std::move(queue.front());queue.pop_front();changed.notify_all();}
    code=api.append(handle,item.data(),(uint32_t)item.size());if(code)fail(code);
   }
   if(handle){if(status.load()){code=api.abort(handle);handle=nullptr;if(code<0)fail(code);}else{code=api.finish(handle,&output);handle=nullptr;if(code)fail(code);}}
  }catch(...){fail(CCX_CONTACT_GPU_FATAL);if(handle){int code=api.abort(handle);if(code<0)fail(code);}}
  changed.notify_all();
 }
 void enqueue(const Item*first,size_t n)noexcept{
  if(!n||status.load())return;
  try{std::vector<Item>copy(first,first+n);std::unique_lock<std::mutex>lock(mutex);
   auto start=std::chrono::steady_clock::now();changed.wait(lock,[this]{return status.load()||closed||queue.size()<queue_limit;});
   producer_wait_seconds+=std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count();
   if(status.load()||closed)return;queue.emplace_back(std::move(copy));submitted_packets+=n;++submitted_chunks;changed.notify_all();
  }catch(const std::bad_alloc&){fail(CCX_CONTACT_GPU_ALLOCATION);}catch(...){fail(CCX_CONTACT_GPU_FATAL);}
 }
 void join(){ {std::lock_guard<std::mutex>lock(mutex);closed=true;}changed.notify_all();if(thread.joinable())thread.join();}
 ~Pipeline(){join();if(output.values)input.release(input.allocator_context,output.values);}
};
struct Worker {std::vector<Item> items;size_t submitted=0;bool disabled=false,claimed=false;int ndof=0;std::array<int,48>dofs{};uint64_t ordinal=0;};
struct Batch {bool ready=false;int nk=0,neq=0,lower=0,offset=0,workers=0;const int *jq=nullptr,*irow=nullptr;size_t bd=0,bu=0;double *d=nullptr,*u=nullptr;std::vector<int32_t>tiles;std::vector<Worker>work;GpuFn gpu=nullptr;uint32_t compact=0;std::unique_ptr<Pipeline>pipeline;};
bool memory_capacity_extension=false;
Batch g;thread_local Worker *local=nullptr;thread_local int local_worker=-1;
void fatal(const char *why){fprintf(stderr,"[CCX-contact-GPU] FATAL %s\n",why);fflush(NULL);ExitProcess(225);}
void *allocate(void*,size_t n){return malloc(n);}
void release(void*,void*p){free(p);}
CCXContactGpuInputV1 make_input(uint32_t chunk){CCXContactGpuInputV1 in{};
 in.abi_version=1;in.struct_bytes=sizeof(in);in.output_struct_bytes=sizeof(CCXContactGpuOutputV1);in.neq=g.neq;in.lower_count=g.lower;in.upper_offset=g.offset;in.workers=g.workers;
 in.irow_count=(uint64_t)g.jq[g.neq]-1;in.tile_count=g.tiles.size();in.jq=g.jq;in.irow=g.irow;in.tile_to_compact=g.tiles.data();in.compact_tiles=g.compact;
 in.chunk_packets=chunk;in.max_device_bytes=UINT64_C(6)*1024*1024*1024;in.alloc=allocate;in.release=release;return in;}
void replay(int w){
 auto &worker=g.work[w];size_t nd=g.neq,nu=(size_t)g.offset+g.lower;double s[3600];
 for(const auto &item:worker.items){
  if(!ccx_contact_packet_expand_v1(&item.packet,s)||!ccx_contact_scatter_apply(3*(item.packet.nm+item.packet.ns),item.dof,g.neq,g.offset,g.jq,g.irow,s,g.d+(size_t)w*nd,g.u+(size_t)w*nu))fatal("CPU packet replay failed");
 }
 worker.items.clear();
}
bool enabled(){const char*p=getenv("CCX_CONTACT_GPU_BATCH");const char*m=getenv("CCX_GPU_MODE");return p&&!strcmp(p,"1")&&m&&!strcmp(m,"gpu");}
GpuFn bridge(){
 static HMODULE module=nullptr;static GpuFn fn=nullptr;if(fn)return fn;
 wchar_t path[32768];DWORD n=GetEnvironmentVariableW(L"CCX_CONTACT_BRIDGE",path,32768);
 if(!n||n>=32768||!((path[0]&&path[1]==L':'&&(path[2]==L'\\'||path[2]==L'/'))||(path[0]==L'\\'&&path[1]==L'\\')))return nullptr;
 module=LoadLibraryExW(path,nullptr,LOAD_WITH_ALTERED_SEARCH_PATH);if(!module)return nullptr;
 using Version=uint32_t(__cdecl*)();auto version=(Version)GetProcAddress(module,"ccx_contact_gpu_abi_version");
 if(!version||version()!=CCX_CONTACT_GPU_ABI_V1){FreeLibrary(module);module=nullptr;return nullptr;}
 fn=(GpuFn)GetProcAddress(module,"ccx_contact_gpu_accumulate");
 stream_fns.begin=(BeginFn)GetProcAddress(module,"ccx_contact_gpu_stream_begin");stream_fns.append=(AppendFn)GetProcAddress(module,"ccx_contact_gpu_stream_append");
 stream_fns.finish=(FinishFn)GetProcAddress(module,"ccx_contact_gpu_stream_finish");stream_fns.abort=(AbortFn)GetProcAddress(module,"ccx_contact_gpu_stream_abort");
 using CapacityFn=int(__cdecl*)();auto capacity=(CapacityFn)GetProcAddress(module,"ccx_contact_gpu_capacity_capability_v1");
 memory_capacity_extension=capacity&&capacity()==1;return fn;
}
}
extern "C" void ccx_contact_batch_prepare(int allowed,int nk,int ne,int ne0,const int*ipkon,const int*kon,
 const char*lakon,int neq,int lower,int offset,const int*jq,const int*irow,int workers,const int*first,const int*last,
 const unsigned char*dm,size_t bd,const unsigned char*um,size_t bu,double*d,double*u){
 g.ready=false;local=nullptr;local_worker=-1;g.pipeline.reset();g.work.clear();g.tiles.clear();
 if(!allowed||!enabled()||nk<=0||ne0<1||ne<=ne0||neq<1||lower<1||offset<lower||workers<1||workers>32||
    !ipkon||!kon||!lakon||!jq||!irow||!first||!last||!dm||!um||!d||!u||
    bd!=((size_t)neq+255)/256||bu!=((size_t)offset+lower+255)/256||
    std::fegetround()!=FE_TONEAREST||(_mm_getcsr()&0xe040))return;
 try {
  // Initial production scope: ordinary quadratic tetrahedra, whose contact
  // faces have six nodes. All current active tail elements are face springs.
  for(int e=0;e<ne0;++e)if(ipkon[e]>=0&&memcmp(lakon+(size_t)e*8,"C3D10   ",8))return;
  size_t active=0;
  for(int e=ne0;e<ne;++e)if(ipkon[e]>=0){
   if(memcmp(lakon+(size_t)e*8,"ESPRNGC",7)||ipkon[e]<1||kon[ipkon[e]-1]!=12)return;
   for(int j=0;j<12;++j)if(kon[ipkon[e]+j]<1||kon[ipkon[e]+j]>nk)return;
   ++active;
  }
  size_t minimum=4096;if(const char *v=getenv("CCX_CONTACT_GPU_BATCH_MIN_ELEMENTS")){char*end;auto x=strtoull(v,&end,10);if(*end||x<1||x>INT_MAX)return;minimum=(size_t)x;}
  if(active<minimum||active>UINT64_C(1024)*1024*1024/sizeof(Item))return;
  if(!getenv("CCX_CONTACT_GPU_BATCH_MIN_ELEMENTS")&&neq<65536)return;
  auto fn=bridge();if(!fn){fprintf(stderr,"[CCX-contact-GPU] fallback=bridge_unavailable\n");return;}
  g.nk=nk;g.neq=neq;g.lower=lower;g.offset=offset;g.workers=workers;g.jq=jq;g.irow=irow;g.bd=bd;g.bu=bu;g.d=d;g.u=u;g.gpu=fn;g.compact=0;
  g.tiles.resize(bd+bu,-1);for(size_t b=0;b<bd;++b)if(dm[b])g.tiles[b]=(int32_t)g.compact++;
  for(size_t b=0;b<bu;++b)if(um[b])g.tiles[bd+b]=(int32_t)g.compact++;
  if(!g.compact)return;
  const char *capacity_opt=getenv("CCX_CONTACT_MEMORY_CAPACITY"),*pipeline_opt=getenv("CCX_CONTACT_GPU_PIPELINE");
  const bool capacity_enabled=memory_capacity_extension&&stream_fns.valid()&&capacity_opt&&!strcmp(capacity_opt,"1")&&pipeline_opt&&!strcmp(pipeline_opt,"1");
  if(capacity_enabled){
   auto option=[](const char*key,uint64_t fallback,uint64_t&value){const char*v=getenv(key);value=fallback;if(!v)return true;char*end=nullptr;unsigned long long n=strtoull(v,&end,10);if(!*v||*v=='-'||end==v||*end)return false;value=n;return true;};
   uint64_t reserve,workspace,chunk,queue,private_limit;
   if(!option("CCX_MEMORY_HOST_RESERVE_BYTES",UINT64_C(6)<<30,reserve)||!option("CCX_MEMORY_WORKSPACE_BYTES",UINT64_C(6)<<30,workspace)||!option("CCX_CONTACT_GPU_PIPELINE_CHUNK",1024,chunk)||!option("CCX_CONTACT_GPU_PIPELINE_QUEUE",4,queue)||!option("CCX_CONTACT_GPU_PRIVATE_BYTES",UINT64_MAX,private_limit))return;
   MEMORYSTATUSEX ms{};ms.dwLength=sizeof(ms);if(!GlobalMemoryStatusEx(&ms))return;
   CcxContactHostBudget budget{(uint64_t)neq,(uint64_t)lower,(uint64_t)offset,(uint64_t)jq[neq]-1,(uint64_t)g.tiles.size(),g.compact,(uint64_t)workers,(uint64_t)active,chunk,queue,sizeof(Item),ms.ullAvailPhys,reserve,workspace};
   CcxContactHostNeed need;
   if(!ccx_contact_host_admissible(budget,need)||need.private_output>private_limit){fprintf(stderr,"[CCX-contact-GPU] fallback=capacity_host_budget available=%llu reserve=%llu needed=%llu private=%llu\n",(unsigned long long)ms.ullAvailPhys,(unsigned long long)reserve,(unsigned long long)need.total,(unsigned long long)need.private_output);return;}
   fprintf(stderr,"[CCX-contact-GPU] capacity_host_admitted=1 needed=%llu worker_shadow=%llu private_output=%llu packet_history=%llu queue=%llu structure=%llu pinned_workspace=%llu pinned_cache=%llu available=%llu reserve=%llu\n",(unsigned long long)need.total,(unsigned long long)need.worker_shadow,(unsigned long long)need.private_output,(unsigned long long)need.saved_packets,(unsigned long long)need.queued_packets,(unsigned long long)need.structure,(unsigned long long)need.pinned_workspace,(unsigned long long)need.pinned_cache,(unsigned long long)ms.ullAvailPhys,(unsigned long long)reserve);
  }else{
   uint64_t private_cap=UINT64_C(1024)*1024*1024;
   if(const char *v=getenv("CCX_CONTACT_GPU_PRIVATE_BYTES")){char *end;auto n=strtoull(v,&end,10);if(*end||n<1||n>private_cap)return;private_cap=n;}
   if((uint64_t)g.compact*256*(unsigned)workers*sizeof(double)>private_cap)return;
  }
  g.work.resize(workers);size_t covered=0;
  for(int w=0;w<workers;++w){
   if(first[w]<ne0||last[w]>=ne||last[w]<first[w]-1)throw std::runtime_error("worker_ranges");
   size_t count=0;for(int e=first[w];e<=last[w];++e)count+=ipkon[e]>=0;
   g.work[w].items.reserve(count);covered+=count;
  }
  if(covered!=active)throw std::runtime_error("worker_coverage");
  if(const char *mode=getenv("CCX_CONTACT_GPU_PIPELINE")){if(!strcmp(mode,"1")){
   if(stream_fns.valid()){
    uint32_t chunk=1024;size_t queue=4;
    if(const char*v=getenv("CCX_CONTACT_GPU_PIPELINE_CHUNK")){char*end;auto n=strtoul(v,&end,10);if(*end||n<1||n>16384)throw std::runtime_error("pipeline_chunk");chunk=(uint32_t)n;}
    if(const char*v=getenv("CCX_CONTACT_GPU_PIPELINE_QUEUE")){char*end;auto n=strtoul(v,&end,10);if(*end||n<1||n>32)throw std::runtime_error("pipeline_queue");queue=(size_t)n;}
    try{g.pipeline=std::make_unique<Pipeline>(stream_fns,make_input(chunk),chunk,queue);}catch(const std::exception&e){fprintf(stderr,"[CCX-contact-GPU] pipeline_unavailable=%s\n",e.what());}
   }else fprintf(stderr,"[CCX-contact-GPU] pipeline_unavailable=extension_missing\n");
  }}
  g.ready=true;
 }catch(const std::exception&e){g.pipeline.reset();g.work.clear();g.tiles.clear();fprintf(stderr,"[CCX-contact-GPU] fallback=prepare_%s\n",e.what());}
}
extern "C" void ccx_contact_batch_worker_begin(int w){local=nullptr;local_worker=-1;if(g.ready&&w>=0&&w<g.workers){local=&g.work[w];local_worker=w;}}
extern "C" void ccx_contact_batch_enabled_(int*on){*on=local&&!local->disabled;}
extern "C" void ccx_contact_batch_element_(const int*dof,const int*n){
 if(!local||local->disabled)return;local->claimed=false;local->ndof=*n;
 if(*n<1||*n>48){replay(local_worker);local->disabled=true;return;}
 std::copy_n(dof,*n,local->dofs.begin());
 for(int i=0;i<*n;++i)if(dof[i]>g.neq||(dof[i]<0&&dof[i]%2)){replay(local_worker);local->disabled=true;return;}
}
extern "C" void ccx_contact_packet_emit_(const int*nm,const int*ns,const double*shpm,const double*shps,const double*core,
 const int*nasym,const int*nmethod,const int*perturb,int*done){
 *done=0;if(!local||local->disabled)return;
 if(local->claimed||3*(*nm+*ns)!=local->ndof||local->items.size()==local->items.capacity())return;
 Item item{};uint32_t flags=(*nasym==0||(*nmethod==4&&*perturb<=1))?CCX_CONTACT_PACKET_SYMMETRIZE_UPPER:0;
 if(!ccx_contact_packet_make_v1(&item.packet,*nm,*ns,shpm,shps,core,flags))return;
 std::copy_n(local->dofs.begin(),local->ndof,item.dof);item.worker=(uint32_t)local_worker;item.ordinal=++local->ordinal;
 local->items.push_back(item);local->claimed=true;*done=1;
 if(g.pipeline&&local->items.size()-local->submitted>=g.pipeline->chunk){
  g.pipeline->enqueue(local->items.data()+local->submitted,g.pipeline->chunk);local->submitted+=g.pipeline->chunk;
 }
}
extern "C" void ccx_contact_batch_finish_(int*done,int*on){
 *done=0;if(!local||local->disabled){*on=0;return;}
 if(local->claimed){*done=1;return;}
 // Current element stayed on its original dense path. Replay the entire
 // queued worker prefix BEFORE its original scatter, then fence this worker.
 replay(local_worker);local->disabled=true;*on=0;
}
extern "C" void ccx_contact_batch_flush(void){
 if(!g.ready)return;
 CCXContactGpuOutputV1 out{};
 try {
  std::vector<Item>joined;size_t count=0;uint32_t eligible=0;
  for(int w=0;w<g.workers;++w)if(!g.work[w].disabled&&!g.work[w].items.empty()){count+=g.work[w].items.size();eligible|=1u<<w;}
  if(!count&&!g.pipeline){g.ready=false;return;}
  bool pipeline=bool(g.pipeline);int status;
  CCXPhaseScope service=ccx_phase_enter("contact_gpu_batch");
  if(pipeline){
   for(int w=0;w<g.workers;++w)if(eligible&(1u<<w)){auto&worker=g.work[w];size_t n=worker.items.size()-worker.submitted;if(n)g.pipeline->enqueue(worker.items.data()+worker.submitted,n);worker.submitted=worker.items.size();}
   g.pipeline->join();status=g.pipeline->status.load();out=g.pipeline->output;g.pipeline->output.values=nullptr;
   fprintf(stderr,"[CCX-contact-GPU] pipeline=1 submitted_packets=%llu submitted_chunks=%llu producer_wait_s=%.9f chunk=%u queue=%llu\n",(unsigned long long)g.pipeline->submitted_packets,(unsigned long long)g.pipeline->submitted_chunks,g.pipeline->producer_wait_seconds,g.pipeline->chunk,(unsigned long long)g.pipeline->queue_limit);
   g.pipeline.reset();
  }else{
   joined.reserve(count);for(int w=0;w<g.workers;++w)if(eligible&(1u<<w))joined.insert(joined.end(),g.work[w].items.begin(),g.work[w].items.end());
   auto in=make_input(4096);in.item_count=joined.size();in.items=joined.data();status=g.gpu(&in,&out);
  }
  ccx_phase_leave(&service);
  if(status>0){CCXPhaseScope end=ccx_phase_enter("contact_gpu_cpu_fallback_api");
    ccx_phase_emit_known_span("contact_gpu_cpu_fallback_api",service.started,end.started-service.started,service.thread_id);
  }else if(!status&&!pipeline){
    ccx_phase_emit_known_span("contact_gpu_cpu_prepare",service.started,out.stats.cpu_preflight_seconds,service.thread_id);
  }
  if(status<0)fatal("contact GPU runtime failure");
  if(!count){free(out.values);out.values=nullptr;g.ready=false;return;}
  if(status){for(int w=0;w<g.workers;++w)if(eligible&(1u<<w))replay(w);fprintf(stderr,"[CCX-contact-GPU] fallback=backend_%d packets=%llu\n",status,(unsigned long long)count);}
  else {
   if(!out.values||out.values_per_worker!=(uint64_t)g.compact*256||
      (pipeline?((out.stats.packet_workers_mask&eligible)!=eligible||(g.workers<32&&(out.stats.packet_workers_mask>>g.workers))):out.stats.packet_workers_mask!=eligible))fatal("invalid contact GPU output contract");
   if(const char *verify=getenv("CCX_CONTACT_GPU_VERIFY")){if(!strcmp(verify,"1")){
    CCX_PROFILE_SCOPE("contact_gpu_verify_cpu");
    for(int w=0;w<g.workers;++w)if(eligible&(1u<<w))replay(w);
    size_t nu=(size_t)g.offset+g.lower;
    for(int w=0;w<g.workers;++w)if(eligible&(1u<<w))for(size_t b=0;b<g.bd+g.bu;++b)if(g.tiles[b]>=0){
     bool diagonal=b<g.bd;size_t first=(diagonal?b:b-g.bd)*256,n=diagonal?(size_t)g.neq:nu;if(first>=n)continue;
     const double *expected=diagonal?g.d+(size_t)w*g.neq:g.u+(size_t)w*nu;
     const double *actual=out.values+(uint64_t)w*out.values_per_worker+(size_t)g.tiles[b]*256;
     if(memcmp(expected+first,actual,std::min<size_t>(256,n-first)*8))fatal("GPU packet comparison failed");
    }
    fprintf(stderr,"[CCX-contact-GPU] verified_all_private_bytes=1 packets=%llu\n",(unsigned long long)count);
   }}
   {CCX_PROFILE_SCOPE("contact_gpu_publish");
   const size_t nu=(size_t)g.offset+g.lower;
   for(int w=0;w<g.workers;++w)if(eligible&(1u<<w)){
    const double *src=out.values+(uint64_t)w*out.values_per_worker;
    for(size_t b=0;b<g.bd+g.bu;++b)if(g.tiles[b]>=0){
     bool diagonal=b<g.bd;size_t first=(diagonal?b:b-g.bd)*256,n=diagonal?(size_t)g.neq:nu;if(first>=n)continue;
     double *dst=diagonal?g.d+(size_t)w*g.neq:g.u+(size_t)w*nu;
     memcpy(dst+first,src+(size_t)g.tiles[b]*256,std::min<size_t>(256,n-first)*8);
    }
   }}
   fprintf(stderr,"[CCX-contact-GPU] committed=1 packets=%llu workers_mask=%u chunks=%u device_peak=%llu bytes_download=%llu backend_s=%.9f\n",(unsigned long long)count,eligible,out.stats.chunks,(unsigned long long)out.stats.device_peak_bytes,(unsigned long long)out.stats.output_bytes,out.stats.host_total_seconds);
   free(out.values);out.values=nullptr;
  }
  g.ready=false;
 }catch(const std::exception&e){
  if(g.pipeline){g.pipeline->join();if(g.pipeline->status.load()<0)fatal("contact GPU runtime failure during host fallback");g.pipeline.reset();}free(out.values);out.values=nullptr;
  for(int w=0;w<g.workers;++w)if(!g.work[w].disabled)replay(w);
  g.ready=false;fprintf(stderr,"[CCX-contact-GPU] fallback=host_%s\n",e.what());
 }
}
