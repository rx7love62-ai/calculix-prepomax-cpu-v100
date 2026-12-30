// Included inside FastV100Session. All descriptors given to cuDSS use FP32.
// The original residual code continues to use values_d, b_d and x_d in FP64.
DeviceBuffer a32, b32, x32, diagonal, correction, mixed_bad;

// The mixed-precision session owns these objects exclusively. The FGMRES
// workspace borrows the original row and column arrays until clear_gpu().
void* gm_workspace = nullptr;
int gm_limit = 0;
double gm_measured = -1;
std::string gm_failure;

bool use_fgmres() const {
    const char* mode = std::getenv("CCX_MIX_SOLVER");
    if (!mode || std::strcmp(mode,"fgmres") == 0) return true;
    if (std::strcmp(mode,"ir") == 0) return false;
    throw std::runtime_error("CCX_MIX_SOLVER must be fgmres or ir");
}

void make_gm_workspace() {
    const auto start = Clock::now();
    gm_limit = int(option("CCX_MIX_GM_STEPS",12,1,24));
    const int status = ccx_fgmres_create_device(&gm_workspace,n,int(cols.size()),
        static_cast<const int*>(rows_d.p),static_cast<const int*>(cols_d.p),gm_limit);
    if (status != CCX_FGMRES_OK)
        throw std::runtime_error("Mixed FGMRES workspace status="+std::to_string(status));
    log_event("mixed_gm_workspace",n,cols.size(),elapsed(start));
}

// z = D (FP32 factorization of D*A*D)^(-1) D v, with FP64 vectors v and z.
// A, b and the candidate stay unscaled. Only the cuDSS buffers use float.
static int apply_mixed_factor(void* ctx,const double* v,double* z) {
    auto& self = *static_cast<FastV100Session*>(ctx);
    try {
        CU(mix_pack(self.n,self.diagonal.p,v,self.b32.p));
        DSS(cudssExecute(self.handle,CUDSS_PHASE_SOLVE,self.config,self.data,self.A,self.X,self.B));
        CU(cudaDeviceSynchronize());
        self.numerical_check();
        CU(mix_update(self.n,self.diagonal.p,self.x32.p,z,false));
        return CCX_FGMRES_OK;
    } catch (const std::exception& e) {
        self.gm_failure = e.what();
        return CCX_FGMRES_FATAL;
    }
}

static int check_mixed_candidate(void* ctx,const double* candidate,double* backward) {
    auto& self = *static_cast<FastV100Session*>(ctx);
    double g = 0, c = 0;
    int status = residual_compute_device(self.residual_state,
        static_cast<const double*>(self.b_d.p),candidate,nullptr,&g,&c);
    if (status != RESIDUAL_SUCCESS || !std::isfinite(g) || !std::isfinite(c) || g < 0 || c < 0)
        return CCX_FGMRES_FATAL;
    *backward = self.gm_measured = std::max(g,c);
    return CCX_FGMRES_OK;
}

void mixed_solve() {
    if (!gm_workspace) {
        mixed_ir_solve();
        return;
    }
    // This is a convergence target for the private iterate only. Every result
    // returned here goes through FastV100Session::solve's existing final check.
    const double target = option("CCX_MIX_IR_TARGET",1e-12,1e-15,
        (using_ldlt || (using_spd && extension)) ? 1e-11 : 1e-9);
    const double budget = option("CCX_MIX_GM_SECONDS",30,0.001,300);
    ccx_fgmres_result info{};
    gm_measured = -1;
    gm_failure.clear();
    const int status = ccx_fgmres_solve_device(gm_workspace,static_cast<const double*>(values_d.p),
        static_cast<const double*>(b_d.p),static_cast<double*>(x_d.p),apply_mixed_factor,
        check_mixed_candidate,this,gm_limit,target,budget,&info);
    log_event("mixed_gm_iterations",n,info.iterations,info.seconds,gm_measured);
    log_event("mixed_gm_status",n,status,0);
    if (status != CCX_FGMRES_OK && status != CCX_FGMRES_ITERATION_LIMIT)
        throw std::runtime_error("Mixed FGMRES status="+std::to_string(status)+" "+gm_failure);
}


void clear_gpu() {
    ccx_fgmres_destroy(gm_workspace);
    gm_workspace = nullptr;
    Session::clear_gpu();  // destroy cuDSS descriptors before freeing their arrays
    a32.release(); b32.release(); x32.release(); diagonal.release();
    correction.release(); mixed_bad.release();
}

void dense(int rhs) {
    if (rhs != 1) throw std::runtime_error("Mixed precision trial requires one RHS");
    if (nrhs == 1) return;
    const size_t count = size_t(n);
    b_d.allocate(count * sizeof(double));
    x_d.allocate(count * sizeof(double));
    if (use_fgmres()) make_gm_workspace();
    else correction.allocate(count * sizeof(double));
    b32.allocate(count * sizeof(float));
    x32.allocate(count * sizeof(float));
    DSS(cudssMatrixCreateDn(&B,n,rhs,n,b32.p,CUDSS_R_32F,CUDSS_LAYOUT_COL_MAJOR));
    DSS(cudssMatrixCreateDn(&X,n,rhs,n,x32.p,CUDSS_R_32F,CUDSS_LAYOUT_COL_MAJOR));
    nrhs = 1;
}

void prepare_scaled_matrix() {
    const auto start = Clock::now();
    unsigned invalid = 0;
    CU(mix_prepare(n,rows_d.p,cols_d.p,values_d.p,diagonal.p,a32.p,mixed_bad.p,&invalid));
    if (invalid) throw std::runtime_error("Mixed precision matrix conversion overflow");
    log_event("mixed_fp32_scaled_csr",n,cols.size(),elapsed(start));
}

void mixed_ir_solve() {
    // D A D y = D (b - A x), then x <- x + D y in FP64.
    // The pre-check controls only the number of corrections. Acceptance still
    // uses the original verifier and original tolerance on the unscaled data.
    const int limit = int(option("CCX_MIX_IR_STEPS",8,0,32));
    const double target = option("CCX_MIX_IR_TARGET",1e-12,1e-15,
        (using_ldlt || (using_spd && extension)) ? 1e-11 : 1e-9);
    const auto total = Clock::now();
    for (int iter = 0; ; ++iter) {
        const auto step = Clock::now();
        CU(mix_pack(n,diagonal.p,iter ? correction.p : b_d.p,b32.p));
        DSS(cudssExecute(handle,CUDSS_PHASE_SOLVE,config,data,A,X,B));
        CU(cudaDeviceSynchronize());
        numerical_check();
        CU(mix_update(n,diagonal.p,x32.p,x_d.p,iter != 0));
        double g = 0, c = 0;
        int status = mix_residual(residual_state,static_cast<const double*>(b_d.p),
            static_cast<const double*>(x_d.p),static_cast<double*>(correction.p),&g,&c);
        if (status != RESIDUAL_SUCCESS || !std::isfinite(g) || !std::isfinite(c) || g < 0 || c < 0)
            throw std::runtime_error("Mixed precision FP64 refinement residual failed");
        log_event(iter ? "mixed_fp64_correction" : "mixed_fp32_initial",
            n,cols.size(),elapsed(step),std::max(g,c));
        if (std::max(g,c) <= target || iter == limit) {
            log_event("mixed_refinement_count",n,iter,elapsed(total),std::max(g,c));
            return;
        }
    }
}
