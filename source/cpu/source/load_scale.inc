/* Reuse only validated vectors from the current private numerical factor.
   The flag is reset when either the handle or its values are replaced. */
static void release_load(void){
    free(repeat_plan.load);
    repeat_plan.load=NULL;
    repeat_plan.pivot=0;
}
static void remember_load(const Call *c){
    wchar_t f[16];
    if(!repeat_plan.numeric || repeat_plan.tr || repeat_plan.local_contact ||
       matrix.mtype!=-2 || !repeat_plan.saved || matrix.n<30000 ||
       !read_env(L"CCX_CPU_REPEAT_LOADS",f,16)||wcscmp(f,L"1") ||
       (read_env(L"CCX_CPU_SCALE_LOAD",f,16)&&!wcscmp(f,L"off")))return;
    const size_t bytes=(size_t)matrix.n*sizeof(double);
    if(!repeat_plan.load && bytes*128<available_bytes(33))
        repeat_plan.load=malloc(bytes*2);
    if(!repeat_plan.load)return;
    int best=0;
    for(int j=1;j<matrix.n;j++)if(fabs(c->b[j])>fabs(c->b[best]))best=j;
    if(!(fabs(c->b[best])>DBL_MIN)){release_load();return;}
    repeat_plan.pivot=best;
    memcpy(repeat_plan.load,c->b,bytes);
    memcpy(repeat_plan.load+matrix.n,c->x,bytes);
}
static bool load_image(const Call *c){
    if(!repeat_plan.load || !repeat_plan.exact || !repeat_plan.numeric)return false;
    const double *b0=repeat_plan.load;
    const double *x0=b0+matrix.n;
    int p=repeat_plan.pivot;
    double ratio=c->b[p]/b0[p];
    if(!isfinite(ratio)||fabs(ratio)>1.e6||fabs(ratio)<1.e-6)return false;
    for(int j=0;j<matrix.n;j++){
        const double u=c->b[j],v=b0[j]*ratio;
        if(!isfinite(v)||!isfinite(u)||(u==0.)!=(b0[j]==0.)||
           fabs(v-u)>32.*DBL_EPSILON*max_double(fabs(u),fabs(v)))return false;
    }
    for(int j=0;j<matrix.n;j++)c->x[j]=x0[j]*ratio;
    double rel=-1.;
    const bool success=adapt_verified(c,&rel) && repeat_plan.last_back<=8.e-15;
    record("SCALE_%s factor=%llu ratio=%.17g relative_rhs=%.17g backward=%.17g",
            success?"ACCEPT":"REJECT",matrix.sequence,ratio,rel,repeat_plan.last_back);
    if(!success)memset(c->x,0,(size_t)matrix.n*sizeof(double));
    return success;
}
