static void configure_threading(cudssHandle_t handle,cudssConfig_t config){
    if(!flag("CCX_CUDSS_MT"))return;
    const char* requested=std::getenv("CCX_CUDSS_THREADS");if(!requested)requested=std::getenv("OMP_NUM_THREADS");
    int threads=requested?std::atoi(requested):8;
    if(threads<1||threads>128)throw std::runtime_error("Invalid cuDSS host thread count");
    // Keep the OpenMP shim loaded while its worker threads exist. Individual
    // cuDSS handles may be destroyed/recreated as matrix structure changes.
    static HMODULE threading_module=LoadLibraryW(L"cudss_mtlayer_vcomp14064_1.dll");
    if(!threading_module)throw std::runtime_error("Cannot load cuDSS threading layer");
    DSS(cudssSetThreadingLayer(handle,"cudss_mtlayer_vcomp14064_1.dll"));
    DSS(cudssConfigSet(config,CUDSS_CONFIG_HOST_NTHREADS,&threads,sizeof(threads)));
    log_event("cudss_host_threads",threads,0,0);
}
