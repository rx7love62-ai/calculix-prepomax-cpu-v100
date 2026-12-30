static void configure_solver_options(cudssConfig_t config){
 const char* order=std::getenv("CCX_V100_ORDER");
 if(order){
  cudssReorderingAlg_t alg=CUDSS_REORDERING_ALG_DEFAULT;
  if(!std::strcmp(order,"amd"))alg=CUDSS_REORDERING_ALG_AMD;
  else if(!std::strcmp(order,"nd"))alg=CUDSS_REORDERING_ALG_NESTED_DISSECTION;
  else if(!std::strcmp(order,"colamd"))alg=CUDSS_REORDERING_ALG_COLAMD;
  else if(!std::strcmp(order,"btf"))alg=CUDSS_REORDERING_ALG_BTF_COLAMD;
  else if(std::strcmp(order,"default"))throw std::runtime_error("Unknown CCX_V100_ORDER");
  if((alg==CUDSS_REORDERING_ALG_COLAMD||alg==CUDSS_REORDERING_ALG_BTF_COLAMD)&&flag("CCX_GPU_HYBRID"))throw std::runtime_error("COLAMD/BTF require device-only mode");
  DSS(cudssConfigSet(config,CUDSS_CONFIG_REORDERING_ALG,&alg,sizeof(alg)));
  log_event("reordering_algorithm",int(alg),0,0);
 }
 const char* panels=std::getenv("CCX_CUDSS_SUPERPANELS");
 if(panels){if(std::strcmp(panels,"0")&&std::strcmp(panels,"1"))throw std::runtime_error("Invalid superpanels setting");int enabled=std::atoi(panels);DSS(cudssConfigSet(config,CUDSS_CONFIG_USE_SUPERPANELS,&enabled,sizeof(enabled)));}
}

static void probe_int_option(cudssConfig_t config,const char* env,cudssConfigParam_t key,int low,int high){
 const char* p=std::getenv(env);if(p){char* end=nullptr;long v=std::strtol(p,&end,10);if(end==p||*end||v<low||v>high)throw std::runtime_error("Invalid probe setting");int x=int(v);DSS(cudssConfigSet(config,key,&x,sizeof(x)));}
 int actual=-999;size_t written=0;auto status=cudssConfigGet(config,key,&actual,sizeof(actual),&written);
 if(status!=CUDSS_STATUS_SUCCESS||written!=sizeof(actual))throw std::runtime_error("Probe effective setting query failed");
 log_event(env,actual,0,0);
}
static void configure_probe(cudssConfig_t config){
 probe_int_option(config,"CCX_PROBE_ND_LEVELS",CUDSS_CONFIG_ND_NLEVELS,1,16);
 probe_int_option(config,"CCX_PROBE_ND_BALANCE",CUDSS_CONFIG_ND_UBFACTOR,1,100);
 probe_int_option(config,"CCX_PROBE_FACTOR_ALG",CUDSS_CONFIG_FACTORIZATION_ALG,0,2);
 probe_int_option(config,"CCX_PROBE_HYBRID_EXEC",CUDSS_CONFIG_HYBRID_EXECUTE_MODE,0,1);
}
template<class T> static void probe_data(cudssHandle_t h,cudssData_t d,cudssDataParam_t key,const char* name){
 T value{};size_t written=0;auto s=cudssDataGet(h,d,key,&value,sizeof(value),&written);
 if(s==CUDSS_STATUS_SUCCESS&&written==sizeof(value))log_event(name,0,static_cast<long long>(value),0);
 else log_event("probe_data_unavailable",int(key),int(s),0);
}
static void probe_analysis(cudssHandle_t h,cudssData_t d){
 probe_data<int64_t>(h,d,CUDSS_DATA_LU_NNZ,"probe_lu_nnz");
 probe_data<int64_t>(h,d,CUDSS_DATA_FLOPS,"probe_factor_flops");
 probe_data<int>(h,d,CUDSS_DATA_NSUPERPANELS,"probe_superpanels");
 int64_t mem[16]{};size_t written=0;auto status=cudssDataGet(h,d,CUDSS_DATA_MEMORY_ESTIMATES,mem,sizeof(mem),&written);
 if(status==CUDSS_STATUS_SUCCESS&&written==sizeof(mem)){
  log_event("probe_device_permanent_bytes",0,mem[0],0);log_event("probe_device_peak_bytes",0,mem[1],0);
  log_event("probe_host_peak_bytes",0,mem[3],0);
 }
 else log_event("probe_memory_unavailable",0,int(status),0);
}
