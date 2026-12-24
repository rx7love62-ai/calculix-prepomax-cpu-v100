#include "wall_residual.h"
typedef int ScaleMatrix(int,int,const int*,const int*,const double*,const double*,float*);
extern ScaleMatrix scale_matrix_sse,scale_matrix_avx;
typedef void Compensate(int,int,const int*,const int*,const double*,const double*,const double*,double*,double*);
extern Compensate compensate_sse,compensate_avx;
/* FP32 factors for symmetric, one-RHS systems. The original FP64 CSR is used
   for refinement and the shared final verification. */
typedef void (__cdecl *FloatPardiso)(void **, const int *, const int *, const int *,
   const int *, const int *, const float *, const int *, const int *, int *, const int *,
   int *, const int *, float *, float *, int *);
typedef void (__cdecl *InitPardiso)(void **,const int *,int *);
typedef struct {
    void *pt[64];
    int ip[64], factor_type;
    bool initialized, active;
    float *a,*b,*x;
    double *scale;
    FloatPardiso run;
} MixedFactor;
static MixedFactor mixed;

typedef struct {
    int n, nnz, mtype, base, order, threads;
    uint64_t allowance_kib, budget_mib;
    unsigned char digest[3][32];
    bool valid;
} MixedAdmission;

static MixedAdmission mixed_rejection;

static void remember_mixed_capacity(const Call *c, uint64_t allowance_kib)
{
    if (!matrix_fingerprint(c)) return;
    mixed_rejection = (MixedAdmission){
        matrix.n, c->rows[matrix.n] - matrix.base, matrix.mtype, matrix.base,
        c->iparm[1], effective_threads, allowance_kib, budget_mb, {{0}}, true
    };
    memcpy(mixed_rejection.digest, matrix.digest, sizeof(matrix.digest));
}

static bool known_mixed_capacity_rejection(const Call *c, uint64_t allowance_kib)
{
    const MixedAdmission *const previous = &mixed_rejection;
    return previous->valid && previous->n == matrix.n &&
           previous->nnz == c->rows[matrix.n] - matrix.base && previous->mtype == matrix.mtype &&
           previous->base == matrix.base && previous->order == c->iparm[1] &&
           previous->threads == effective_threads && previous->budget_mib == budget_mb &&
           allowance_kib <= previous->allowance_kib &&
           matrix_fingerprint(c) && !memcmp(previous->digest, matrix.digest, sizeof(matrix.digest));
}

static int float_phase(const Call *c, int phase)
{
    int error=0, quiet=0, one=1, perm=0;
    mixed.run(mixed.pt,&one,&one,&mixed.factor_type,&phase,c->n,mixed.a,c->rows,c->columns,
              &perm,&one,mixed.ip,&quiet,mixed.b,mixed.x,&error);
    return error;
}
static void clear_mixed(const Call *c)
{
    if (mixed.initialized) {
        const int err=float_phase(c,-1);
        if (err) fail(-1,"could not release private FP32 factor error=%d",err);
    }
    free(mixed.scale); free(mixed.a); free(mixed.b); free(mixed.x);
    memset(&mixed,0,sizeof(mixed));
}
static bool factor_mixed(const Call *c,int report)
{
    const bool headroom = read_policy == POLICY_BALANCED;
    if (*c->nrhs != 1 || !symmetric()) return false;
    HMODULE h=GetModuleHandleW(L"mkl_rt.2.dll");
    if (!h) return false;
    InitPardiso init=(InitPardiso)GetProcAddress(h,"pardisoinit");
    mixed.run=(FloatPardiso)GetProcAddress(h,"pardiso_");
    if (!init || !mixed.run) return false;
    const int n=matrix.n, base=matrix.base, nz=c->rows[n]-base;
    const uint64_t initial_allowance = available_bytes(11);
    if (((uint64_t)nz * 4 + (uint64_t)n * 16 + 8 * MIB) >= initial_allowance) return false;
    if (known_mixed_capacity_rejection(c, initial_allowance / KIB)) {
        record("MIXED_SKIP factor=%llu reason=repeated_capacity", matrix.sequence);
        return false;
    }
    mixed_rejection.valid = false;
    mixed.a=malloc((size_t)nz*sizeof(float)); mixed.scale=calloc((size_t)n,sizeof(double));
    mixed.b=malloc((size_t)n*sizeof(float)); mixed.x=malloc((size_t)n*sizeof(float));
    bool valid=mixed.a&&mixed.scale&&mixed.b&&mixed.x;
    for (int row=0;valid&&row<n;++row) {
        for (int k=c->rows[row]-base;k<c->rows[row+1]-base;++k) {
            if (c->columns[k]-base==row && c->values[k]!=0.0) {
                mixed.scale[row]=1.0/sqrt(fabs(c->values[k])); break;
            }
        }
        valid=isfinite(mixed.scale[row])&&mixed.scale[row]>0.0;
    }
    if(wall_active && valid) {
        ScaleMatrix *scale=!strcmp(wall_isa(),"AVX2")?scale_matrix_avx:scale_matrix_sse;
        const ULONGLONG start=GetTickCount64();
        valid=scale(n,base,c->rows,c->columns,c->values,mixed.scale,mixed.a)!=0;
        record("WALL_ISA selected=%s scale_ms=%llu",wall_isa(),GetTickCount64()-start);
    } else
    for (int row=0;valid&&row<n;++row) {
        for (int k=c->rows[row]-base;k<c->rows[row+1]-base;++k) {
            const int col=c->columns[k]-base;
            mixed.a[k]=(float)(c->values[k]*mixed.scale[row]*mixed.scale[col]);
            if (!isfinite(mixed.a[k])) {valid=false; break;}
        }
    }
    if (!valid) {clear_mixed(c); return false;}
    mixed.factor_type=wall_active?wall_method:*c->mtype;
    init(mixed.pt,&mixed.factor_type,mixed.ip);
    mixed.ip[0]=1; mixed.ip[1]=c->iparm[1]; mixed.ip[7]=0;
    mixed.ip[17]=-1; mixed.ip[27]=1; mixed.ip[34]=c->iparm[34]; mixed.ip[59]=0;
    mixed.initialized=true;
    if(wall_active){
        if(requested_order<0 && effective_threads>=12)mixed.ip[1]=3;
        mixed.ip[23]=1;
        wchar_t block[24];
        if(!read_env(L"CCX_CPU_WALL_BLOCK",block,24)||wcscmp(block,L"vbsr")==0){
            mixed.ip[36]=-100;
            record("WALL_VBSR percent=100 order=%d",mixed.ip[1]);
        }
        mixed.ip[10]=mixed.ip[12]=0;
    }
    ULONGLONG t1=GetTickCount64();
    int err=float_phase(c,11);
    if(wall_active) record("WALL_PHASE stage=11 ms=%llu rc=%d",GetTickCount64()-t1,err);
    const int sym=mixed.ip[14],perm=mixed.ip[15],fac=mixed.ip[16];
    const uint64_t total=sym>=0&&perm>=0&&fac>=0?larger((uint64_t)sym,(uint64_t)perm+fac):UINT64_MAX;
    const uint64_t spare=available_bytes(22)/KIB;
    record("MIXED_PLAN factor=%llu n=%d cap_mib=%llu ooc_workspace_mib=%llu headroom=%d symbolic=%d permanent=%d numeric=%d available_kib=%llu",
       matrix.sequence,n,commit_limit_mb,budget_mb,headroom,sym,perm,fac,spare);
    if (err || fac<=0 || mixed.ip[17]<0 || (uint64_t)fac>=spare || (!headroom && total>=budget_mb*KIB)) {
        record("MIXED_SKIP factor=%llu reason=admission error=%d",matrix.sequence,err);
        if (!err && fac > 0 && mixed.ip[17] >= 0) {
            remember_mixed_capacity(c, initial_allowance / KIB);
        }
        clear_mixed(c); return false;
    }
    t1=GetTickCount64();
    err=float_phase(c,22);
    if(wall_active)record("WALL_PHASE stage=22 ms=%llu rc=%d perturbed=%d negative=%d",GetTickCount64()-t1,err,mixed.ip[13],mixed.ip[22]);
    if (err || (wall_active && (mixed.ip[13] || (mixed.factor_type==-2 && mixed.ip[22])))) {
        record("MIXED_SKIP factor=%llu reason=factor error=%d",matrix.sequence,err);
        clear_mixed(c); return false;
    }
    mixed.active=true;
    matrix.mode=INCORE;
    *c->error=0;
    if (report>=0) c->iparm[17]=report;
    record("MIXED_FACTOR factor=%llu n=%d files=0",matrix.sequence,n);
    return true;
}
static bool solve_mixed(const Call *c)
{
    if (*c->nrhs!=1) return false;
    const int n=matrix.n,base=matrix.base;
    double *r=matrix.work, *x=c->x, bn=0, previous=INFINITY;
    for (int i=0;i<n;++i) {r[i]=c->b[i]; x[i]=0;bn=max_double(bn,fabs(r[i]));}
    if (bn==0) {record("MIXED_SOLVE factor=%llu iterations=0 zero_rhs=1",matrix.sequence);return true;}
    for (int it=1;it<=(wall_active?12:8);++it) {
        double largest=0;
        for (int i=0;i<n;++i) largest=max_double(largest,fabs(mixed.scale[i]*r[i]));
        if (!(largest>0 && isfinite(largest))) return false;
        for (int i=0;i<n;++i) mixed.b[i]=(float)(mixed.scale[i]*r[i]/largest);
        const ULONGLONG t2=GetTickCount64();
        if (float_phase(c,33)) return false;
        if(wall_active)record("WALL_PHASE stage=33 ms=%llu",GetTickCount64()-t2);
        double xn=0;
        for (int i=0;i<n;++i) {
            x[i]+=mixed.scale[i]*(double)mixed.x[i]*largest;
            if (!isfinite(x[i])) return false;
            xn=max_double(xn,fabs(x[i]));
            if(!wall_active)r[i]=c->b[i];
        }
        if (wall_active) {
            const ULONGLONG start=GetTickCount64();
            wall_residual(n,base,c->rows,c->columns,c->values,c->b,x,r);
            record("WALL_MATVEC iter=%d ms=%llu",it,GetTickCount64()-start);
        } else for (int i=0;i<n;++i) for (int k=c->rows[i]-base;k<c->rows[i+1]-base;++k) {
            const int j=c->columns[k]-base;
            r[i]-=c->values[k]*x[j];
            if (j!=i) r[j]-=c->values[k]*x[i];
        }
        double rn=0;
        for (int i=0;i<n;++i) {if (!isfinite(r[i])) return false; rn=max_double(rn,fabs(r[i]));}
        const double denominator=matrix.matrix_norm*xn+bn;
        if (!isfinite(denominator)||denominator<=0) return false;
        if (wall_active && rn/denominator<2e-15 && rn/bn>5e-11 &&
            (uint64_t)n*sizeof(double)<available_bytes(33)) {
            const ULONGLONG start=GetTickCount64();
            double *low=malloc((size_t)n*sizeof(*low));
            if(!low)return false;
            Compensate *accurate=!strcmp(wall_isa(),"AVX2")?compensate_avx:compensate_sse;
            const double raw=rn/bn;
            accurate(n,base,c->rows,c->columns,c->values,c->b,x,r,low);
            free(low);rn=0;
            for(int j=0;j<n;++j){if(!isfinite(r[j]))return false;rn=max_double(rn,fabs(r[j]));}
            record("WALL_COMPENSATE iter=%d ms=%llu raw=%.17g compensated=%.17g",it,GetTickCount64()-start,raw,rn/bn);
        }
        const double eta=rn/denominator, rhs_relative=rn/bn;
        record("MIXED_ITER factor=%llu iter=%d backward=%.17g relative_rhs=%.17g",matrix.sequence,it,eta,rhs_relative);
        if (eta<=(wall_active?1e-15:5e-15) && rhs_relative<=(wall_active?5e-11:1e-9)) {
            record("MIXED_SOLVE factor=%llu iterations=%d",matrix.sequence,it);*c->error=0;return true;
        }
        if (rn>=previous*.99) return false;
        previous=rn;
    }
    return false;
}
