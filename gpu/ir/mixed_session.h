// Included inside FastV100Session. All descriptors given to cuDSS use FP32.
// The original residual code continues to use values_d, b_d and x_d in FP64.
DeviceBuffer a32, b32, x32, diagonal, correction, mixed_bad;

void clear_gpu() {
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
    correction.allocate(count * sizeof(double));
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

void mixed_solve(double& last_g,double& last_c) {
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
            last_g=g;last_c=c;
            log_event("mixed_refinement_count",n,iter,elapsed(total),std::max(g,c));
            return;
        }
    }
}
