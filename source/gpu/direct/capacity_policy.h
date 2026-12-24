// Capacity admission and bounded automatic profiles. FP64/GENERAL is unchanged.
#include <mutex>
#include <unordered_map>
#include "capacity_budget.h"
#include "pinned_pool.h"
struct CapacityState {
 PinnedPool pinned;
 std::mutex mutex;std::unordered_map<void*,size_t> live;
 uint64_t owned=0,peak=0,device_reserve=768ULL<<20,future_reserve=256ULL<<20,host_reserve=6ULL<<30,cap=0;
 int64_t mem[16]{};int64_t minimum=0,limit=0;
 bool force_hybrid=false,nd12=false,auto_nd_order=true;int register_memory=1,pinned_handler=1;
 std::string mode;
 static uint64_t option_bytes(const char*name,uint64_t fallback,uint64_t unit,uint64_t minimum=0){
  const char*p=std::getenv(name);if(!p)return fallback;char*end=nullptr;unsigned long long v=std::strtoull(p,&end,10);
  if(!*p||*p=='-'||end==p||*end||v>UINT64_MAX/unit||v*unit<minimum)throw std::runtime_error(std::string("Invalid capacity option ")+name);
  return v*unit;
 }
 static int option_bool(const char*name,int fallback){
  const char*p=std::getenv(name);if(!p)return fallback;
  if(!std::strcmp(p,"0"))return 0;if(!std::strcmp(p,"1"))return 1;
  throw std::runtime_error(std::string("Expected 0 or 1 for ")+name);
 }
 void options(){const char*p=std::getenv("CCX_CAPACITY_MODE");mode=p?p:"";
  const char*order=std::getenv("CCX_V100_ORDER");
  auto_nd_order=!order||!std::strcmp(order,"default")||!std::strcmp(order,"nd");
  register_memory=option_bool("CCX_CAPACITY_REGISTER_MEMORY",1);
  pinned_handler=option_bool("CCX_CAPACITY_PINNED",1);
  if(!mode.empty()&&pinned_handler&&!register_memory)throw std::runtime_error("Custom pinned handler requires CCX_CAPACITY_REGISTER_MEMORY=1");
  if(!mode.empty()&&mode!="normal"&&mode!="fixed75"&&mode!="adaptive"&&mode!="auto")throw std::runtime_error("Unknown CCX_CAPACITY_MODE");
  device_reserve=option_bytes("CCX_CAPACITY_DEVICE_RESERVE_MIB",768ULL<<20,1ULL<<20);
  future_reserve=option_bytes("CCX_CAPACITY_FUTURE_DEVICE_MIB",256ULL<<20,1ULL<<20);
  host_reserve=option_bytes("CCX_CAPACITY_HOST_RESERVE_GIB",6ULL<<30,1ULL<<30,6ULL<<30);
  cap=option_bytes("CCX_CAPACITY_DEVICE_LIMIT_BYTES",0,1);pinned.reserve=host_reserve;
  if(!mode.empty()&&mode!="normal"&&flag("CCX_PROBE_HYBRID_EXEC"))throw std::runtime_error("cuDSS 1.0 memory/execute combination unsupported by documented API");
  device_reserve=option_bytes("CCX_MEMORY_DEVICE_RESERVE_BYTES",device_reserve,1);
  future_reserve=option_bytes("CCX_MEMORY_WORKSPACE_BYTES",future_reserve,1);
 }
 std::string key()const{std::string k=mode+"/"+std::to_string(device_reserve)+"/"+std::to_string(future_reserve)+"/"+std::to_string(host_reserve)+"/"+std::to_string(cap)+"/"+std::to_string(register_memory)+"/"+std::to_string(pinned_handler);
  for(const char*name:{"CCX_GPU_HYBRID","CCX_V100_ORDER","CCX_CUDSS_SUPERPANELS","CCX_PROBE_ND_LEVELS","CCX_PROBE_ND_BALANCE","CCX_PROBE_FACTOR_ALG","CCX_PROBE_HYBRID_EXEC","CCX_CAPACITY_CERTIFIED_SPD","CCX_CAPACITY_PINNED","CCX_CAPACITY_REGISTER_MEMORY","CCX_CUDSS_MT","CCX_CUDSS_THREADS","OMP_NUM_THREADS"}){const char*v=std::getenv(name);k+="/";k+=v?v:"";}return k;
 }
 // Selection is independent of CUDA so all capacity boundaries can be tested.
 // A fixed pattern can advance at most twice; rebuilding a new pattern resets it.
 int retry_for_budget(uint64_t required,uint64_t available_budget){
  if(mode!="auto"||!auto_nd_order||force_hybrid||required<=available_budget)return 0;
  if(!nd12){nd12=true;return 1;}
  force_hybrid=true;return 2;
 }
 int effective_registration()const{return mode=="auto"?(force_hybrid?0:1):register_memory;}
 int effective_pinned_handler()const{return mode=="auto"?0:pinned_handler;}
 void configure_auto_profile(cudssConfig_t config){
  if(mode!="auto")return;
  // The launcher uses explicit BTF for MORTAR. Never override that choice,
  // or a user-selected AMD/COLAMD, to gain capacity at a different ordering.
  if(!auto_nd_order){log_event("capacity_auto_explicit_order_preserved",0,0,0);return;}
  const int nd=nd12?12:16;
  const cudssReorderingAlg_t order=CUDSS_REORDERING_ALG_NESTED_DISSECTION;
  const cudssFactorizationAlg_t factor=CUDSS_FACTORIZATION_ALG_DEFAULT;
  const int enabled=1,disabled=0;
  DSS(cudssConfigSet(config,CUDSS_CONFIG_ND_NLEVELS,&nd,sizeof(nd)));
  DSS(cudssConfigSet(config,CUDSS_CONFIG_REORDERING_ALG,&order,sizeof(order)));
  DSS(cudssConfigSet(config,CUDSS_CONFIG_FACTORIZATION_ALG,&factor,sizeof(factor)));
  DSS(cudssConfigSet(config,CUDSS_CONFIG_USE_SUPERPANELS,&enabled,sizeof(enabled)));
  DSS(cudssConfigSet(config,CUDSS_CONFIG_HYBRID_EXECUTE_MODE,&disabled,sizeof(disabled)));
  int actual=-1;size_t written=0;
  DSS(cudssConfigGet(config,CUDSS_CONFIG_ND_NLEVELS,&actual,sizeof(actual),&written));
  if(written!=sizeof(actual)||actual!=nd)throw std::runtime_error("Capacity automatic ND readback mismatch");
  log_event("capacity_auto_nd_levels",actual,0,0);
  log_event(force_hybrid?"capacity_auto_profile_hybrid_nd12":(nd12?"capacity_auto_profile_gpu_nd12":"capacity_auto_profile_gpu_nd16"),nd,0,0);
 }
 static uint64_t available_host(){MEMORYSTATUSEX m{};m.dwLength=sizeof(m);if(!GlobalMemoryStatusEx(&m))throw std::runtime_error("Host memory query failed");return m.ullAvailPhys;}
 static int alloc(void*ctx,void**ptr,size_t n,cudaStream_t){auto&s=*(CapacityState*)ctx;std::lock_guard<std::mutex>g(s.mutex);size_t free=0,total=0;
  if(!n){*ptr=nullptr;return 0;}
  if(cudaMemGetInfo(&free,&total)!=cudaSuccess||free<s.device_reserve||n>free-s.device_reserve)return 1;
  if(cudaMalloc(ptr,n)!=cudaSuccess)return 1;
  try{s.live.emplace(*ptr,n);}catch(...){cudaFree(*ptr);*ptr=nullptr;return 1;}s.owned+=n;s.peak=std::max(s.peak,s.owned);return 0;
 }
 static int release(void*ctx,void*ptr,size_t n,cudaStream_t){auto&s=*(CapacityState*)ctx;std::lock_guard<std::mutex>g(s.mutex);auto i=s.live.find(ptr);
  if(!ptr&&!n)return 0;
  if(i==s.live.end()||i->second!=n)return 1;if(cudaFree(ptr)!=cudaSuccess)return 1;s.owned-=n;s.live.erase(i);return 0;
 }
 void attach(cudssHandle_t handle){cudssDeviceMemHandler_t x{};x.ctx=this;x.device_alloc=alloc;x.device_free=release;std::strcpy(x.name,"ccx-capacity-budget");DSS(cudssSetDeviceMemHandler(handle,&x));
  if(effective_pinned_handler()){cudssPinnedMemHandler_t ph{};ph.ctx=&pinned;ph.pinned_alloc=PinnedPool::alloc;ph.pinned_free=PinnedPool::release;std::strcpy(ph.name,"ccx-capacity1-prefault");DSS(cudssSetPinnedMemHandler(handle,&ph));}
 }
 void configure_registration(cudssConfig_t config){
  const int selected=effective_registration();
  DSS(cudssConfigSet(config,CUDSS_CONFIG_USE_CUDA_REGISTER_MEMORY,&selected,sizeof(selected)));
  int actual=-1;size_t written=0;DSS(cudssConfigGet(config,CUDSS_CONFIG_USE_CUDA_REGISTER_MEMORY,&actual,sizeof(actual),&written));
  if(written!=sizeof(actual)||actual!=selected)throw std::runtime_error("Capacity register-memory readback mismatch");
  log_event("capacity_register_memory",actual,0,0);
  log_event("capacity_custom_pinned_handler",!mode.empty()&&effective_pinned_handler()?1:0,0,0);
 }
 void log_pinned(){log_event("capacity_pinned_owned",0,pinned.current,0);log_event("capacity_pinned_peak",0,pinned.peak,pinned.allocation_seconds);}
 uint64_t host_bound(bool hybrid)const{return uint64_t(hybrid?std::max(mem[3],mem[5]):mem[3]);}
 bool should_rebuild_for_host(bool reused_analysis,bool hybrid,uint64_t available)const{
  return reused_analysis&&!capacity_host_admissible(available,host_reserve,host_bound(hybrid));
 }
 uint64_t budget(){size_t free=0,total=0;CU(cudaMemGetInfo(&free,&total));uint64_t b=capacity_budget_bytes(free,owned,device_reserve,future_reserve,cap);
  log_event("capacity_gpu_free",0,free,0);log_event("capacity_solver_owned",0,owned,0);log_event("capacity_solver_budget",0,b,0);return b;
 }
 void estimate(cudssHandle_t h,cudssData_t d,bool hybrid){size_t written=0;DSS(cudssDataGet(h,d,CUDSS_DATA_MEMORY_ESTIMATES,mem,sizeof(mem),&written));
  if(written!=sizeof(mem))throw std::runtime_error("Unexpected capacity estimate layout");
  if(mem[6]!=CUDSS_MEMORY_ESTIMATE_STATE_FINAL)throw std::runtime_error("Capacity requires final complete memory estimate");
  for(int k=0;k<6;++k)if(mem[k]<0)throw std::runtime_error("Negative capacity estimate");minimum=0;
  if(hybrid){DSS(cudssDataGet(h,d,CUDSS_DATA_HYBRID_DEVICE_MEMORY_MIN,&minimum,sizeof(minimum),&written));if(written!=sizeof(minimum)||minimum<1)throw std::runtime_error("Invalid Hybrid minimum estimate");}
  log_event("capacity_estimated_device_peak",0,mem[1],0);log_event("capacity_estimated_host_peak",0,mem[3],0);log_event("capacity_hybrid_min",0,minimum,0);log_event("capacity_hybrid_host_max",0,mem[5],0);
 }
 void admit(cudssConfig_t config,bool hybrid,bool adaptive){uint64_t available=available_host(),host_need=host_bound(hybrid);
  log_event("capacity_host_available",0,available,0);log_event("capacity_host_conservative_bound",0,host_need,0);
  // Conservative: upper bound is charged again even when analysis already owns part.
  if(!capacity_host_admissible(available,host_reserve,host_need))throw std::runtime_error("Capacity host RAM estimate plus reserve does not fit");
  uint64_t b=budget();if(hybrid){if(adaptive){limit=int64_t(b);DSS(cudssConfigSet(config,CUDSS_CONFIG_HYBRID_DEVICE_MEMORY_LIMIT,&limit,sizeof(limit)));}
   if(limit<minimum||uint64_t(limit)>b)throw std::runtime_error("Capacity Hybrid device limit is outside admissible range");
   log_event("capacity_hybrid_limit",0,limit,0);
  }else if(uint64_t(mem[1])>b){
   if(mode=="auto"&&!auto_nd_order)throw std::runtime_error("Capacity GPU budget is insufficient for the preserved explicit ordering; automatic ND/Hybrid switch is disabled for AMD/BTF/COLAMD");
   throw std::runtime_error("Capacity pure-GPU estimate exceeds budget");
  }
 }
};
