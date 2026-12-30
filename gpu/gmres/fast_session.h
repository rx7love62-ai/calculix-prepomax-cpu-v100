#include "residual.h"
#include "mixed_api.h"
#include "capture.h"
#include "fgmres.h"
struct FastV100Session:Session,CaptureState {
 CapacityState capacity;
 #include "mixed_session.h"
 bool rejected_extension=false;
 bool using_spd=false,using_ldlt=false;
 bool short_lived=false;
 bool extension=false;
 bool recoverable=false,started12=false;
 // Only a numerical failure in the new geometry route qualifies for reattempt.
 void numerical_check(){
   try{check_info();}catch(const std::exception& ex){
     if((using_ldlt||(extension&&using_spd))&&std::string(ex.what()).find("cuDSS numerical info=")==0)recoverable=true;
     throw;
   }
 }
 void retry_general(){
   if((!using_ldlt&&(!extension||!using_spd))||!recoverable||factored_input_values.empty()||input_rows.empty()||input_cols.empty())
       throw std::runtime_error("Missing eligible numerical retry");
   auto ia=std::move(input_rows);auto ja=std::move(input_cols);auto av=std::move(factored_input_values);
   const int old_n=n,old_type=input_type;
   rejected_extension=true;recoverable=false;
   input_dimension=0;factor_cache_valid=false;fp64_analysis_valid=false;
   log_event(using_ldlt?"ldlt_general_numerical_retry":"large_hex_general_numerical_retry",old_n,av.size(),0);
   factor(old_n,old_type,av.data(),ia.data(),ja.data());
 }
 bool capacity_hybrid=false;
 std::string capacity_key;
 void* residual_state=nullptr;
 void* resident_values_state=nullptr;
 bool residual_device_borrowed=false;
 void* recycle_state=nullptr;
 bool recycle_pending=false;
 int recycle_age=0,recycle_capacity=0;
 double last_factor_seconds=0;
 std::string recycle_error;
 bool factor_cache_valid=false,residual_values_current=false;
 int input_dimension=0,input_type=0,input_base=0;
 std::vector<int> input_rows,input_cols,source_index;
 std::vector<double> factored_input_values,residual;
 ~FastV100Session(){cudaSetDevice(0);residual_destroy(residual_state);resident_values_destroy(resident_values_state);ccx_fgmres_destroy(recycle_state);clear_gpu();}
 static double option(const char* name,double fallback,double minimum,double maximum){
  const char* p=std::getenv(name);if(!p)return fallback;char* end=nullptr;double v=std::strtod(p,&end);
  if(end==p||*end||!std::isfinite(v)||v<minimum||v>maximum)return fallback;return v;
 }
 void discard_recycle(){
  // The residual handle may borrow recycle_state's current A. Destroy it
  // before freeing that allocation, even if the next operation is a fallback.
  // Recreating its tiny summary buffer is preferable to any stale binding.
  if(recycle_state&&residual_state){residual_destroy(residual_state);residual_state=nullptr;residual_values_current=false;}
  ccx_fgmres_destroy(recycle_state);recycle_state=nullptr;recycle_capacity=0;recycle_pending=false;recycle_age=0;
 }
 void host_prepare_values(const double* input){
  values.resize(cols.size());
  norm_a=0;
  for(int r=0;r<n;++r){double sum=0;
   for(int k=rows[r];k<rows[r+1];++k){const double v=input[source_index.empty()?k:source_index[k]];
    if(!std::isfinite(v))throw std::runtime_error("Nonfinite matrix coefficient");
    values[k]=v;sum+=std::fabs(v);}
   if(sum==0||!std::isfinite(sum))throw std::runtime_error("Zero/overflowing matrix row rejected");
   norm_a=std::max(norm_a,sum);
  }
 }
 void prepare_device_values(const double* input,int input_nnz,double* output){
  const auto started=Clock::now();
  if(!resident_values_state)resident_values_state=resident_values_create(0,n,int(cols.size()),
    input_nnz,source_index.empty()?nullptr:source_index.data(),static_cast<const int*>(rows_d.p));
  if(!resident_values_state){
   // A generic map can require extra device storage. Retain a bounded-memory
   // CPU preparation fallback while still borrowing solver values for residuals.
   host_prepare_values(input);CU(cudaMemcpy(output,values.data(),cols.size()*sizeof(double),cudaMemcpyHostToDevice));
   log_event("csr_prepare_host_resource_fallback",n,cols.size(),elapsed(started));return;
  }
  if(resident_values_prepare(resident_values_state,input,output,&norm_a)!=RESIDUAL_SUCCESS)
   throw std::runtime_error("Resident CSR preparation rejected invalid/zero/overflow matrix or CUDA failure");
  log_event("csr_prepare_v100",n,cols.size(),elapsed(started));
  log_event("coefficient_upload_bytes",n,8LL*input_nnz,0);
  if(short_lived){
    // Preparation has synchronized the norm and finite-value validation.
    // The original full values_d stay alive for factorization and residuals.
    resident_values_destroy(resident_values_state);resident_values_state=nullptr;
    log_event("single_step_mapping_release_bytes",n,source_index.empty()?0LL:4LL*cols.size()+8LL*input_nnz,0);
  }
 }
 void residual_device(const double* current){
  if(!current)throw std::runtime_error("Missing current FP64 device matrix");
  if(residual_state&&!residual_device_borrowed){residual_destroy(residual_state);residual_state=nullptr;}
  if(!residual_state)residual_state=residual_create_device(0,n,int(cols.size()),
    static_cast<const int*>(rows_d.p),static_cast<const int*>(cols_d.p),current,norm_a);
  else if(residual_update_device(residual_state,current,norm_a)!=RESIDUAL_SUCCESS)
    throw std::runtime_error("Current FP64 device residual update failed");
  if(!residual_state)throw std::runtime_error("Current FP64 device residual create failed");
  residual_device_borrowed=true;residual_values_current=true;
 }
 bool prepare_recycle(const double* input,int input_nnz){
  const auto started=Clock::now();const int limit=int(option("CCX_V100_RECYCLE_MAX_ITERS",8,1,12));
  if(recycle_state&&recycle_capacity!=limit)discard_recycle();
  int status=CCX_FGMRES_OK;
  if(!recycle_state){status=ccx_fgmres_create(&recycle_state,n,int(cols.size()),
    static_cast<const int*>(rows_d.p),static_cast<const int*>(cols_d.p),limit);
    if(status==CCX_FGMRES_OK)recycle_capacity=limit;}
  if(status==CCX_FGMRES_FATAL)throw std::runtime_error("Retained LU preparation CUDA failure");
  if(status!=CCX_FGMRES_OK){log_event("recycle_prepare_fallback",n,cols.size(),elapsed(started),status);discard_recycle();return false;}
  double* current=ccx_fgmres_begin_values_update(recycle_state);
  if(!current)throw std::runtime_error("Cannot prepare current retained-LU values");
  prepare_device_values(input,input_nnz,current);
  if(ccx_fgmres_commit_values_update(recycle_state)!=CCX_FGMRES_OK)
    throw std::runtime_error("Cannot publish current retained-LU values");
  residual_device(current);recycle_pending=true;factor_cache_valid=true;factored=true;
  log_event("recycle_current_matrix_prepared",n,cols.size(),elapsed(started));return true;
 }
 static int apply_retained(void* p,const double* in,double* out){
  auto* self=static_cast<FastV100Session*>(p);
  try{
   CU(cudaMemcpy(self->b_d.p,in,size_t(self->n)*sizeof(double),cudaMemcpyDeviceToDevice));
   const auto status=cudssExecute(self->handle,CUDSS_PHASE_SOLVE,self->config,self->data,self->A,self->X,self->B);
   if(status!=CUDSS_STATUS_SUCCESS){self->recycle_error="Retained cuDSS SOLVE rejected preconditioner";return CCX_FGMRES_STAGNATION;}
   CU(cudaDeviceSynchronize());
   try{self->check_info();}catch(const std::exception& e){self->recycle_error=e.what();return CCX_FGMRES_STAGNATION;}
   CU(cudaMemcpy(out,self->x_d.p,size_t(self->n)*sizeof(double),cudaMemcpyDeviceToDevice));return 0;
  }catch(const std::exception& e){self->recycle_error=e.what();return CCX_FGMRES_FATAL;}
 }
 void factor(int dim,int mtype,const double* a,const int* ia,const int* ja){
  CU(cudaSetDevice(0));
  try {
// Exact input comparisons guard both caches. Coefficients are never approximated
// to decide reuse. A fresh RHS is solved and verified even if A is unchanged.
auto total=Clock::now();auto preparation=total;
if(flag("CCX_V100_RECYCLE")) throw std::runtime_error("Mixed precision trial requires CCX_V100_RECYCLE=0");
capacity.options();
const std::string requested_capacity_key=capacity.key();
if(requested_capacity_key!=capacity_key){
    factor_cache_valid=false;fp64_analysis_valid=false;
    started12=false;capacity.force_hybrid=false;capacity.nd12=false;capacity_key=requested_capacity_key;
    log_event("capacity_configuration_invalidated",0,0,0);
}
if(dim<1||!a||!ia||!ja)throw std::runtime_error("Invalid sparse matrix pointers/size");
int base=ia[0];if(base!=0&&base!=1)throw std::runtime_error("Only CSR base zero/one is supported");
long long input_nnz=static_cast<long long>(ia[dim])-base;
if(input_nnz<1||input_nnz>INT_MAX)throw std::runtime_error("LP64 nonzero limit");
bool sym=(mtype==2||mtype==-2);
if(!sym&&mtype!=1&&mtype!=11)throw std::runtime_error("Unsupported matrix type");
recoverable=false;
const bool requested=flag("CCX_CAPACITY_CERTIFIED_SPD");
extension=requested&&std::getenv("CCX_LARGE_HEX_N")!=nullptr;
const bool prev_spd=using_spd;
using_spd=requested&&(!extension||(!rejected_extension&&sym&&
    std::to_string(dim)==std::getenv("CCX_LARGE_HEX_N")&&capacity.mode=="auto"&&capacity.auto_nd_order));
if(extension&&!using_spd)log_event("large_hex_general_guard",dim,input_nnz,0);
if(using_spd){
 if(!sym||capacity.mode.empty())throw std::runtime_error("Certified SPD requires symmetric native flag and capacity mode");
 for(int r=0;r<dim;++r){bool found=false;
  if(ia[r]<base||ia[r+1]<ia[r]||static_cast<long long>(ia[r+1])-base>input_nnz)throw std::runtime_error("Certified SPD CSR rows invalid");
  for(int k=ia[r]-base;k<ia[r+1]-base;++k)if(ja[k]-base==r){found=true;if(!std::isfinite(a[k]))throw std::runtime_error("Nonfinite diagonal");
      if(a[k]<=0){if(!extension)throw std::runtime_error("Certified SPD diagonal must be positive");
        using_spd=false;rejected_extension=true;log_event("large_hex_nonpositive_diagonal",dim,input_nnz,0);}
      break;}
  if(!found)throw std::runtime_error("Certified SPD diagonal missing");
 }
 if(using_spd)log_event("capacity_certified_spd_explicit",dim,input_nnz,0);
}
const bool prev_ldlt=using_ldlt;
// Native -2/2 indicate symmetric upper storage, not definiteness. Keep
// unsymmetric contact, BTF, explicitly disabled policies and small jobs intact.
const bool large_symmetric_auto=dim>=200000&&!std::getenv("CCX_V100_LDLT")&&
    flag("CCX_V100_AUTO_SYMMETRIC");
using_ldlt=!requested&&!rejected_extension&&sym&&capacity.mode=="auto"&&capacity.auto_nd_order&&
           (large_symmetric_auto||flag("CCX_V100_LDLT"))&&!flag("CCX_V100_RECYCLE")&&!flag("CCX_V100_STRICT_RESIDUAL_SETUP")&&
           !flag("CCX_V100_DISABLE_RESIDENT_BRIDGE")&&!std::getenv("CCX_V100_CAPTURE_DIR");
if(prev_spd!=using_spd||prev_ldlt!=using_ldlt){factor_cache_valid=false;fp64_analysis_valid=false;input_dimension=0;}
short_lived=using_spd&&std::getenv("CCX_SINGLE_LINEAR_N")&&
   std::to_string(dim)==std::getenv("CCX_SINGLE_LINEAR_N")&&!flag("CCX_V100_RECYCLE");
bool pattern_same=input_dimension==dim&&input_type==mtype&&input_base==base&&
    input_rows.size()==size_t(dim)+1&&input_cols.size()==size_t(input_nnz)&&
    std::equal(input_rows.begin(),input_rows.end(),ia)&&std::equal(input_cols.begin(),input_cols.end(),ja);
n=dim;factored=false;
const bool use_resident = !flag("CCX_V100_DISABLE_RESIDENT_BRIDGE") &&
                          !flag("CCX_V100_STRICT_RESIDUAL_SETUP");
const int recycle_min_n=int(option("CCX_V100_RECYCLE_MIN_N",10000,0,INT_MAX));
// Tiny systems do not amortize Krylov setup and retain the direct solver's
// numerical path. Explicit zero is reserved for controlled unit comparisons.
const bool eligible=use_resident&&n>=recycle_min_n&&pattern_same&&factor_cache_valid&&fp64_analysis_valid&&handle&&A&&residual_state&&flag("CCX_V100_RECYCLE")&&
 recycle_age<int(option("CCX_V100_RECYCLE_MAX_AGE",12,1,100))&&!flag("CCX_GPU_DISABLE_REUSE");
if(pattern_same&&factor_cache_valid&&!recycle_pending&&residual_state&&
   residual_device_borrowed==use_resident&&!flag("CCX_FP64_DISABLE_VALUE_REUSE")&&
   factored_input_values.size()==size_t(input_nnz)&&
   std::memcmp(factored_input_values.data(),a,size_t(input_nnz)*sizeof(double))==0){
    factored=true;
    log_event("factor_reused_exact_values",n,cols.size(),elapsed(total));
    log_event("v100_factor_total",n,cols.size(),elapsed(total));
    return;
}
factor_cache_valid=false;residual_values_current=false;
if(flag("CCX_V100_RECYCLE")&&n<recycle_min_n)
    log_event("recycle_direct_small_matrix",n,cols.size(),0);
if(!pattern_same){
    capacity.force_hybrid=false;capacity.nd12=false;
    discard_recycle();

    fp64_analysis_valid=false; // structure now owned by this session alone
    started12=false;
    if(using_spd&&capacity.mode=="auto"&&capacity.auto_nd_order&&dim>=900000&&input_nnz>=35LL*dim &&
       !flag("CCX_KEEP_ND16")){
        capacity.nd12=true;started12=true;log_event("large_spd_first_nd12",dim,input_nnz,0);
    }
    // F heuristic from an 8 GiB WDDM board. Choose a first ordering only.
    // The actual cuDSS peak, free device bytes and host guard remain mandatory.
    if(capacity.mode=="auto" && capacity.auto_nd_order &&
       (using_spd||using_ldlt) && !flag("CCX_RTX_DISABLE_PREDICTION")){
        const auto free_budget=capacity.budget();
        const uint64_t lower_estimate=uint64_t(input_nnz)*174ULL;
        if(flag("CCX_RTX_HYBRID_FIRST")||(dim>=700000 && input_nnz>=32LL*dim && lower_estimate>free_budget)){
            capacity.force_hybrid=true;capacity.nd12=true;started12=false;
            log_event("rtx_hybrid_first",dim,lower_estimate,0);
        }else if(flag("CCX_RTX_ND12_FIRST")){
            capacity.nd12=true;started12=true;log_event("rtx_nd12_first",dim,input_nnz,0);
        }
    }
    input_dimension=0; // A failed rebuild must never publish a cache key.
    bool upper_ordered=sym;bool identity=!sym;
    std::vector<int> counts(n,0);
    for(int r=0;r<n;++r){
        if(ia[r]<base||ia[r+1]<ia[r]||static_cast<long long>(ia[r+1])-base>input_nnz)
            throw std::runtime_error("Invalid CSR row offsets");
        for(int k=ia[r]-base;k<ia[r+1]-base;++k){int col=ja[k]-base;
            if(col<0||col>=n||(sym&&col<r))throw std::runtime_error("Invalid CSR column/upper storage");
            if(k>ia[r]-base&&ja[k]<=ja[k-1]){identity=false;upper_ordered=false;}
            ++counts[r];if(sym&&col!=r)++counts[col];
        }
    }
    rows.resize(size_t(n)+1);rows[0]=0;
    for(int r=0;r<n;++r){long long next=static_cast<long long>(rows[r])+counts[r];
        if(next>INT_MAX)throw std::runtime_error("Expanded CSR exceeds LP64");rows[r+1]=int(next);}
    cols.resize(rows[n]);
    if(identity){
        std::vector<int>().swap(source_index);
        for(int k=0;k<rows[n];++k)cols[k]=ja[k]-base;
        log_event("sorted_general_map_bypassed_bytes",n,4LL*cols.size(),0);
    } else {
    source_index.resize(rows[n]);auto cursor=rows;
    for(int r=0;r<n;++r)for(int k=ia[r]-base;k<ia[r+1]-base;++k){int col=ja[k]-base;int pos=cursor[r]++;
        cols[pos]=col;source_index[pos]=k;
        if(sym&&col!=r){pos=cursor[col]++;cols[pos]=r;source_index[pos]=k;}
    }
    // Symmetric expansion visits lower entries in ascending row order,
    // then appends the checked strictly ascending upper row.
    if(upper_ordered)log_event("rtx_skip_second_sort_scan",n,cols.size(),0);
    else {
    std::vector<std::pair<int,int>> temp;
    for(int r=0;r<n;++r){
        bool sorted=true;for(int k=rows[r]+1;k<rows[r+1];++k)if(cols[k]<=cols[k-1]){sorted=false;break;}
        if(sorted)continue;
        temp.clear();for(int k=rows[r];k<rows[r+1];++k)temp.emplace_back(cols[k],source_index[k]);
        std::sort(temp.begin(),temp.end());int k=rows[r],previous=-1;
        for(auto e:temp){if(e.first==previous)throw std::runtime_error("Duplicate CSR entry rejected");
            previous=e.first;cols[k]=e.first;source_index[k++]=e.second;}
    }
    }
    }
    // A certified one-step tetrahedral SPD job needs no retained input key.
    // Keep its canonical CSR and residual. The hex numerical retry still needs the input.
    if(short_lived && !extension && !std::getenv("CCX_V100_CAPTURE_DIR")){
        input_rows.clear();input_cols.clear();
        log_event("rtx_skip_retained_key_bytes",n,4LL*(n+1+input_nnz),0);
    }else{input_rows.assign(ia,ia+size_t(n)+1);input_cols.assign(ja,ja+input_nnz);}
    input_dimension=n;input_type=mtype;input_base=base;
}else log_event("csr_mapping_reused_exact_pattern",n,cols.size(),0);
// Host materialization is only required by the legacy/strict path or explicit
// research snapshots. The normal path validates and converts on the GPU below.
const char* capture_dir = std::getenv("CCX_V100_CAPTURE_DIR");
const bool host_materialize = !use_resident || (capture_dir && *capture_dir);
if (host_materialize) {
    host_prepare_values(a);
}else {
    std::vector<double>().swap(values);
    log_event("host_full_values_avoided_bytes",n,8LL*cols.size(),0);
}
log_event("csr_prepare",n,cols.size(),elapsed(preparation));
if(short_lived && !extension && !host_materialize){
    factored_input_values.clear();log_event("rtx_skip_retained_values_bytes",n,input_nnz*8LL,0);
}else factored_input_values.assign(a,a+input_nnz);

    if(!pattern_same || residual_device_borrowed != use_resident) {
      residual_destroy(residual_state);residual_state=nullptr;
      resident_values_destroy(resident_values_state);resident_values_state=nullptr;
    }
    capture_matrix(n,rows,cols,values);
    if(eligible&&prepare_recycle(a,int(input_nnz))){log_event("v100_factor_total",n,cols.size(),elapsed(total));return;}
    factor_prepared(a,int(input_nnz),use_resident);
    log_event("v100_factor_total",n,cols.size(),elapsed(total));
  }catch(...){factor_cache_valid=false;factored=false;residual_values_current=false;
    input_dimension=0;fp64_analysis_valid=false;discard_recycle();
    residual_destroy(residual_state);residual_state=nullptr;
    resident_values_destroy(resident_values_state);resident_values_state=nullptr;throw;}
 }
// Included inside MixedSession. The parent prepares and validates the canonical
// full, zero-based CSR and clears residual_state when its structure changes.
// Keep a separate key for the matrix actually analyzed by the FP64 GPU handle:
// the parent's current input key may describe a later matrix tried in FP32.
bool fp64_analysis_valid = false;
// The only writer to rows and cols invalidates fp64_analysis_valid BEFORE
// modifying either array, after input type/base and exact IA + JA comparison.

void factor_prepared(const double* input_a, int input_nnz, bool use_resident) {

    const auto total = Clock::now();
    CU(cudaSetDevice(0));

    factor_cache_valid = false;
    factored = false;
    // A direct refactor may follow a prepared current-A FGMRES attempt. Its
    // residual binding/norm must be refreshed even if row/column arrays match.
    residual_values_current = false;
    try {
        if (n < 1 || rows.size() != size_t(n) + 1 || rows.front() != 0
            || cols.empty() || cols.size() > size_t(INT_MAX)
            || (!use_resident && values.size() != cols.size()) || rows.back() != int(cols.size()))
            throw std::runtime_error("Invalid prepared GPU FP64 CSR");

        const bool reuse = handle && config && data && A && fp64_analysis_valid
            && !flag("CCX_GPU_DISABLE_REUSE");
        const auto transfer = Clock::now();
        if (!reuse) {
            discard_recycle();
            fp64_analysis_valid = false;
            // Session::clear_gpu releases device objects only. The already
            // prepared n/rows/cols/values remain intact; do not copy or sort them.
            // Both helpers can borrow the solver's old arrays. Retire them
            // before releasing those arrays, even if only reuse was disabled.
            residual_destroy(residual_state); residual_state = nullptr;
            resident_values_destroy(resident_values_state); resident_values_state = nullptr;
            clear_gpu();
            cudaDeviceProp properties{};
            CU(cudaGetDeviceProperties(&properties, 0));
            if (!ppm_v100::supported(properties.name,properties.major,properties.minor))
                throw std::runtime_error("Unsupported CUDA device zero for cuDSS");
            DSS(cudssCreate(&handle));
            DSS(cudssConfigCreate(&config));
            configure_threading(handle, config);configure_solver_options(config);configure_probe(config);
            capacity.options();
            capacity.configure_auto_profile(config);
            // Refine against the original matrix in FP64, never the rounded one.
            int fp32_ir = 0;
            DSS(cudssConfigSet(config,CUDSS_CONFIG_IR_N_STEPS,&fp32_ir,sizeof(fp32_ir)));
            if(using_spd){
                cudssPivotType_t pivot=CUDSS_PIVOT_NONE;cudssMatchingAlg_t matching=CUDSS_MATCHING_ALG_NONE;
                DSS(cudssConfigSet(config,CUDSS_CONFIG_PIVOT_TYPE,&pivot,sizeof(pivot)));
                DSS(cudssConfigSet(config,CUDSS_CONFIG_MATCHING_ALG,&matching,sizeof(matching)));
            }
            if(!capacity.mode.empty())capacity.attach(handle);
            capacity.configure_registration(config);
            DSS(cudssDataCreate(handle, &data));
            capacity_hybrid=capacity.mode.empty()?flag("CCX_GPU_HYBRID"):(capacity.mode=="fixed75"||capacity.mode=="adaptive"||capacity.force_hybrid);
            if (capacity_hybrid) {
                int enabled = 1;
                DSS(cudssConfigSet(config, CUDSS_CONFIG_HYBRID_MEMORY_MODE, &enabled, sizeof(enabled)));
                size_t available = 0, total_memory = 0;
                CU(cudaMemGetInfo(&available, &total_memory));
                if(capacity.mode.empty()||capacity.mode=="fixed75"){
                  int64_t limit = static_cast<int64_t>(available * .75);capacity.limit=limit;
                  DSS(cudssConfigSet(config, CUDSS_CONFIG_HYBRID_DEVICE_MEMORY_LIMIT, &limit, sizeof(limit)));
                }
            }
            rows_d.allocate(rows.size() * sizeof(int));
            cols_d.allocate(cols.size() * sizeof(int));
            values_d.allocate(cols.size() * sizeof(double));
            a32.allocate(cols.size() * sizeof(float));
            diagonal.allocate(size_t(n) * sizeof(double));
            mixed_bad.allocate(sizeof(unsigned));
            rows_d.upload(rows.data(), rows_d.bytes);
            cols_d.upload(cols.data(), cols_d.bytes);
            log_event("structure_upload_bytes",n,rows_d.bytes+cols_d.bytes,0);
            DSS(cudssMatrixCreateCsr(&A, n, n, cols.size(), rows_d.p, nullptr, cols_d.p, a32.p,
                CUDSS_R_32I, CUDSS_R_32I, CUDSS_R_32F, using_spd?CUDSS_MTYPE_SPD:(using_ldlt?CUDSS_MTYPE_SYMMETRIC:CUDSS_MTYPE_GENERAL), CUDSS_MVIEW_FULL, CUDSS_BASE_ZERO));
            log_event(using_spd?"capacity_matrix_explicit_spd":(using_ldlt?"capacity_matrix_ldlt":"capacity_matrix_general"),n,cols.size(),0);
        }
        // Every invocation that reaches here represents a new numerical matrix.
        // Exact-value factor reuse is decided by the parent before this method.
        if (use_resident) {
            prepare_device_values(input_a,input_nnz,static_cast<double*>(values_d.p));
        } else values_d.upload(values.data(), cols.size() * sizeof(double));
        prepare_scaled_matrix();
        // Current values are now safely in the anchor buffer. Retire the old
        // Krylov workspace before refactorization needs its peak working memory.
        discard_recycle();
        dense(1);
        log_event("fp64_allocation_upload", n, cols.size(), elapsed(transfer));

        if (!reuse) {
            const auto analysis_start = Clock::now();
            DSS(cudssExecute(handle, CUDSS_PHASE_ANALYSIS, config, data, A, X, B));
            CU(cudaDeviceSynchronize());
            check_info();
            log_event("host_pattern_clone_avoided_bytes",n,4LL*(rows.size()+cols.size()),0);
            fp64_analysis_valid = true;
            log_event("analysis", n, cols.size(), elapsed(analysis_start));
            probe_analysis(handle,data);
            if(!capacity.mode.empty()){
                capacity.estimate(handle,data,capacity_hybrid);
            }
        } else {
            log_event("analysis_reused_exact_pattern", n, cols.size(), 0);
        }

        if(!capacity.mode.empty()){
            // Recheck the live budget even when the pattern analysis is reused.
            // A coefficient update may arrive after other GPU work has consumed
            // memory. Do not perform a normal refactor beyond the new budget.
            const uint64_t available_budget=capacity.budget();
            if(started12&&!capacity.force_hybrid&&uint64_t(capacity.mem[1])>available_budget){
                if(!capacity.nd12){
                    capacity.nd12=true;capacity.force_hybrid=true;started12=false;
                    log_event("capacity_retry_hybrid",2,capacity.mem[1],0);
                    fp64_analysis_valid=false;factor_prepared(input_a,input_nnz,use_resident);return;
                }
                // Try both GPU-only orderings before committing to hybrid.
                log_event("capacity_retry_nd16",16,capacity.mem[1],0);
                capacity.nd12=false;fp64_analysis_valid=false;
                factor_prepared(input_a,input_nnz,use_resident);return;
            }
            const int transition=capacity.retry_for_budget(uint64_t(capacity.mem[1]),available_budget);
            if(transition){
                log_event(transition==1?"capacity_retry_nd12":"capacity_retry_hybrid",transition,capacity.mem[1],0);
                fp64_analysis_valid=false;factor_prepared(input_a,input_nnz,use_resident);return;
            }
            // The published estimates are totals, not a measured lower bound
            // on retained allocations. Never subtract RSS or an estimated
            // permanent amount. If that conservative check would reject a
            // reuse, release retained factors and perform one fresh analysis.
            // The recursive invocation has reuse=false, so this cannot loop.
            if(capacity.should_rebuild_for_host(reuse,capacity_hybrid,capacity.available_host())){
                log_event("capacity_release_retained_for_host_budget",n,capacity.host_bound(capacity_hybrid),0);
                fp64_analysis_valid=false;factor_prepared(input_a,input_nnz,use_resident);return;
            }
            capacity.admit(config,capacity_hybrid,capacity.mode!="fixed75");
        }
        const auto factor_start = Clock::now();
        DSS(cudssExecute(handle, CUDSS_PHASE_FACTORIZATION, config, data, A, X, B));
        CU(cudaDeviceSynchronize());
        numerical_check();
        if(using_ldlt){
            int pivots=-1;size_t written=0;
            auto status=cudssDataGet(handle,data,CUDSS_DATA_NPIVOTS,&pivots,sizeof(pivots),&written);
            log_event("ldlt_perturbed_1x1_pivots",n,pivots,0);
            if(status!=CUDSS_STATUS_SUCCESS||written!=sizeof(pivots)||pivots!=0){
                recoverable=true;
                throw std::runtime_error("Indefinite pivot check requires GENERAL");
            }
        }
        last_factor_seconds=elapsed(factor_start);
        log_event("factor", n, cols.size(), last_factor_seconds);
        if(!capacity.mode.empty())capacity.log_pinned();

        const auto residual_setup = Clock::now();
        if (!residual_state) {
            residual_values_current = false;
            residual_device_borrowed = use_resident;
            residual_state = use_resident ? residual_create_device(0, n, int(cols.size()),
                static_cast<const int*>(rows_d.p), static_cast<const int*>(cols_d.p),
                static_cast<const double*>(values_d.p), norm_a) :
                (flag("CCX_V100_STRICT_RESIDUAL_SETUP") ? residual_create(0, n, int(cols.size()), rows.data(), cols.data(), values.data()) : residual_create_validated(0, n, int(cols.size()), rows.data(), cols.data(), values.data(), norm_a));
            if (!residual_state)
                throw std::runtime_error("GPU FP64 cannot create original-matrix residual state");
        } else if (!residual_values_current) {
            if ((use_resident ? residual_update_device(residual_state,
                    static_cast<const double*>(values_d.p), norm_a) :
                (flag("CCX_V100_STRICT_RESIDUAL_SETUP") ? residual_update_values(residual_state, values.data()) : residual_update_values_validated(residual_state, values.data(), norm_a))) != RESIDUAL_SUCCESS) {
                residual_destroy(residual_state);
                residual_state = nullptr;
                throw std::runtime_error("GPU FP64 residual coefficient update failed");
            }
        }
        if (!use_resident) residual.resize(size_t(n));
        residual_values_current = true;
        log_event("fp64_residual_setup", n, cols.size(), elapsed(residual_setup));

        factor_cache_valid = true;
        factored = true;
        recycle_pending=false;recycle_age=0;
        log_event("factor_total", n, cols.size(), elapsed(total));

    } catch (...) {
        factor_cache_valid = false;
        fp64_analysis_valid = false;
        residual_values_current = false;
        factored = false;
        throw;
    }
}

void solve(int rhs, const double* b, double* x) {
    if(!capacity.mode.empty()&&rhs!=1)throw std::runtime_error("Capacity mode currently requires one RHS analyzed with matching shape");
    if (!b || !x || rhs < 1 || rhs > 4096)
        throw std::runtime_error("Invalid GPU FP64 solve arguments");
    capture_rhs(rhs,b);
    CU(cudaSetDevice(0));
    if (!factored || !factor_cache_valid || !residual_state || !residual_values_current)
        throw std::runtime_error("GPU FP64 has no current factor or residual verification state");
    const auto total = Clock::now();
    try {
        const size_t entries = size_t(n) * size_t(rhs);
        const size_t bytes = entries * sizeof(double);
        // The parent normally resolves aliasing. Keep this method correct when
        // called directly as well, without copying non-overlapping RHS arrays.
        const uintptr_t b_address = reinterpret_cast<uintptr_t>(b);
        const uintptr_t x_address = reinterpret_cast<uintptr_t>(x);
        const bool overlap = b_address <= x_address ? x_address - b_address < bytes : b_address - x_address < bytes;
        std::vector<double> saved_rhs;
        if (overlap) {
            saved_rhs.assign(b, b + entries);
            b = saved_rhs.data();
        }
        if(recycle_pending){
            bool accepted=false;
            const auto attempt=Clock::now();
            ccx_fgmres_result result{};
            if(rhs==1){
                dense(1);recycle_error.clear();
                const double default_budget=std::min(1.0,std::max(.02,last_factor_seconds*.35));
                const double budget=option("CCX_V100_RECYCLE_BUDGET_SECONDS",default_budget,.001,30);
                const double tolerance=option("CCX_V100_RECYCLE_RTOL",1e-12,1e-15,1e-12);
                const int status=ccx_fgmres_solve(recycle_state,b,static_cast<double*>(x_d.p),
                    apply_retained,this,recycle_capacity,tolerance,budget,&result);
                log_event("recycle_fgmres",n,cols.size(),result.seconds,
                    std::isfinite(result.relative_residual)?result.relative_residual:-1);
                std::fprintf(stdout,"[CCX-cuDSS] recycle_detail iterations=%d applications=%d status=%d age=%d budget=%.6f\n",result.iterations,result.applications,status,recycle_age,budget);std::fflush(stdout);
                if(status==CCX_FGMRES_FATAL)throw std::runtime_error("Retained LU FGMRES CUDA failure: "+recycle_error);
                if(status==CCX_FGMRES_OK&&result.seconds<=budget){
                    // The old cuDSS descriptors are scratch for preconditioning;
                    // verification always uses the ORIGINAL current RHS and A.
                    b_d.upload(b,bytes);double global=0,component=0;
                    const int verified=residual_compute_device(residual_state,
                        static_cast<const double*>(b_d.p),static_cast<const double*>(x_d.p),nullptr,&global,&component);
                    const double strict=option("CCX_V100_RECYCLE_BACKWARD",1e-11,1e-15,1e-11);
                    accepted=verified==RESIDUAL_SUCCESS&&std::isfinite(global)&&std::isfinite(component)&&
                        global>=0&&component>=0&&global<=strict&&component<=strict;
                    if(accepted){
                        CU(cudaMemcpy(x,x_d.p,bytes,cudaMemcpyDeviceToHost));++recycle_age;
                        log_event("recycle_accepted",n,cols.size(),elapsed(attempt),component);
                        log_event("solve_verified",n,cols.size(),elapsed(total),global);
                        log_event("componentwise_verified",n,cols.size(),0,component);
                        capture_solution(rhs,x);return;
                    }
                    log_event("recycle_true_residual_fallback",n,cols.size(),elapsed(attempt),component);
                }
            }
            // Keep the current nonlinear/contact trial unchanged. Recover the
            // exact current coefficients from the retained host input snapshot;
            // normal resident operation intentionally has no host CSR values.
            log_event("recycle_current_fp64_fallback",n,cols.size(),elapsed(attempt));
            factor_prepared(factored_input_values.data(),int(factored_input_values.size()),true);
        }
        dense(rhs);
        b_d.upload(b, bytes);
        const auto solve_start = Clock::now();
        mixed_solve();
        if (!residual_device_borrowed) CU(cudaMemcpy(x, x_d.p, bytes, cudaMemcpyDeviceToHost));
        log_event(residual_device_borrowed ? "mixed_solve_device" : "mixed_solve_download",
                  n, cols.size(), elapsed(solve_start));

        if (!residual_device_borrowed) residual.resize(size_t(n));
        double max_global = 0, max_component = 0;
        const auto verification_start = Clock::now();
        for (int j = 0; j < rhs; ++j) {
            double global = 0, component = 0;
            const int status = residual_device_borrowed ? residual_compute_device(residual_state,
                static_cast<const double*>(b_d.p) + size_t(j) * n,
                static_cast<const double*>(x_d.p) + size_t(j) * n,
                nullptr, &global, &component) : residual_compute(residual_state, b + size_t(j) * n,
                x + size_t(j) * n, residual.data(), &global, &component);
            if (status != RESIDUAL_SUCCESS || !std::isfinite(global) || !std::isfinite(component)
                || global < 0 || component < 0 || global > 1e-9 || component > 1e-9 ||
                ((using_ldlt||(using_spd&&extension))&&(global>1e-11||component>1e-11)))
            {
                if((using_ldlt||(extension&&using_spd))&&status==RESIDUAL_SUCCESS&&residual_device_borrowed)recoverable=true;
                throw std::runtime_error("Mixed precision original-matrix FP64 verification failed");
            }
            max_global = std::max(max_global, global);
            max_component = std::max(max_component, component);
        }
        log_event("fp64_residual_v100", n, cols.size(), elapsed(verification_start), max_component);
        if (residual_device_borrowed) {
            const auto download = Clock::now();
            CU(cudaMemcpy(x, x_d.p, bytes, cudaMemcpyDeviceToHost));
            log_event("fp64_verified_solution_download", n, cols.size(), elapsed(download));
        }
        // No acceptance event is emitted until every RHS has passed.
        log_event("solve_verified", n, cols.size(), elapsed(total), max_global);
        log_event("componentwise_verified", n, cols.size(), 0, max_component);
        capture_solution(rhs,x);
    } catch (...) {
        factor_cache_valid = false;
        fp64_analysis_valid = false;
        residual_values_current = false;
        factored = false;
        throw;
    }
}

};
