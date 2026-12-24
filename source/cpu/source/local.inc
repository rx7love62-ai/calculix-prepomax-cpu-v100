/* Exact support Woodbury solver. A = A0 + E D E^T.
   E selects affected equations, D may be nonsymmetric or singular.
   The response basis is local to this factorization; never reuse it after
   a refactor. Selection is by every stored FP64 entry (no drop tolerance).
   Failure in any test returns to the ordinary current-matrix factorization. */
#define PATCH_MAX 128
#define PATCH_BATCH 48
typedef struct {
    double *z[PATCH_MAX]; /* A0^-1 E, stored columnwise */
    int id[PATCH_MAX],use[PATCH_MAX],pos[PATCH_MAX];
    int r,nz,count,newcols;
    bool ready,disabled;
    double change[PATCH_MAX][PATCH_MAX],lu[PATCH_MAX][PATCH_MAX];
    double gram[PATCH_MAX][PATCH_MAX];
    int piv[PATCH_MAX];
    double cond;
} Patch;
static Patch patch;
static void patch_release(void){
    for(int j=0;j<patch.count;++j)free(patch.z[j]);
    memset(&patch,0,sizeof(patch));
}
static int patch_index(int id){
    for(int j=0;j<patch.r;++j)if(patch.use[j]==id)return j;
    if(patch.r>=PATCH_MAX)return -1;
    patch.use[patch.r]=id;
    return patch.r++;
}
static bool patch_scan(const Call *c){
    patch.ready=false;
    if(!repeat_plan.local || !repeat_plan.numeric || !repeat_plan.saved ||
       repeat_plan.exact || !repeat_plan.same || patch.disabled)return false;
    const ULONGLONG start=GetTickCount64();
    const size_t width=(size_t)matrix.n*sizeof(double);
    patch.r=0;patch.nz=0;patch.newcols=0;
    memset(patch.change,0,sizeof(patch.change));
    for(int i=0;i<matrix.n;i++){
        const int lo=repeat_plan.rows[i]-matrix.base,hi=repeat_plan.rows[i+1]-matrix.base;
        if(!memcmp(c->values+lo,repeat_plan.saved+lo,(size_t)(hi-lo)*sizeof(double)))continue;
        for(int k=lo;k<hi;k++){
            if(c->values[k]==repeat_plan.saved[k])continue;
            const int j=repeat_plan.cols[k]-matrix.base;
            int u=patch_index(i),v=patch_index(j);
            if(u<0 || v<0){
                record("LOCAL_SKIP factor=%llu reason=spread support_gt=%d",matrix.sequence,PATCH_MAX);
                return false;
            }
            const double diff=c->values[k]-repeat_plan.saved[k];
            if(!isfinite(diff))return false;
            patch.change[u][v]=diff;
            if(symmetric())patch.change[v][u]=diff;
            patch.nz++;
        }
    }
    if(!patch.nz)return false;
    for(int j=0;j<patch.r;j++){
        int k=0;
        while(k<patch.count && patch.id[k]!=patch.use[j])k++;
        if(k==patch.count){k=-1;patch.newcols++;}
        patch.pos[j]=k;
    }
    if(patch.count+patch.newcols>PATCH_MAX){
        patch_release();
        return false;
    }
    const int nr=patch.newcols<PATCH_BATCH?patch.newcols:PATCH_BATCH;
    const uint64_t mem=(uint64_t)(patch.count+patch.newcols+2*nr+3)*width;
    const uint64_t avail=available_bytes(33);
    if(mem>512*MIB || mem>avail/6 || mem>budget_mb*MIB/8 ||
       (uint64_t)(repeat_plan.permanent+0ULL+repeat_plan.factors)*KIB+mem+
       (uint64_t)repeat_plan.nnz*12+(uint64_t)matrix.n*12>=budget_mb*MIB) {
        record("LOCAL_SKIP factor=%llu reason=capacity bytes=%llu",matrix.sequence,mem);
        return false;
    }
    /* One multi-RHS call is substantially cheaper than r individual
       solves. Amortize over recurring loads only under the same RAM gates. */
    const unsigned allowance=repeat_plan.multi_update && patch.newcols<=32 ? 12 :
        (repeat_plan.local_contact && repeat_plan.uses>=2 ? 9 : 5);
    if(!repeat_plan.force_local && (repeat_plan.cost_ms<90 ||
        (repeat_plan.last_solve_ms>0 && (ULONGLONG)patch.newcols*repeat_plan.last_solve_ms>repeat_plan.cost_ms*allowance))){
        record("LOCAL_SKIP factor=%llu reason=cost rank_bound=%d new_columns=%d",matrix.sequence,patch.r,patch.newcols);
        return false;
    }
    record("LOCAL_DELTA factor=%llu entries=%d support=%d first_equation=%d last_equation=%d saved_columns=%d new_columns=%d scan_ms=%llu",
        matrix.sequence,patch.nz,patch.r,patch.use[0]+matrix.base,patch.use[patch.r-1]+matrix.base,patch.r-patch.newcols,patch.newcols,GetTickCount64()-start);
    patch.ready=true;
    return true;
}
/* Multi-RHS internal solve only. The public ABI stays at one RHS. */
static int patch_basis(void){
    if(!patch.newcols)return 1;
    const size_t n=(size_t)matrix.n;
    const int cap=patch.newcols<PATCH_BATCH?patch.newcols:PATCH_BATCH;
    if(n*(size_t)cap>INT_MAX)return 0;
    double *buf=calloc(2*n*(size_t)cap,sizeof(double));
    if(!buf)return 0;
    double *out=buf+n*cap;
    int result=1;
    for(int j=0;j<patch.r;){
        int which[PATCH_BATCH],nr=0;
        memset(buf,0,2*n*(size_t)cap*sizeof(double));
        for(;j<patch.r && nr<cap;j++)if(patch.pos[j]<0){
            which[nr]=j;buf[n*nr+patch.use[j]]=1;nr++;
        }
        if(!nr)break;
        int one=1,perm=0,quiet=0,err=INT_MAX,phase=33;
        /* Basis only. Do not ask PARDISO to refine every unit load.
           The current full solution is always verified and refined. */
        const int refine=repeat_plan.ip[7];
        repeat_plan.ip[7]=0;
        provider(repeat_plan.pt,&one,&one,&repeat_plan.actual_type,&phase,&repeat_plan.n,
            repeat_plan.saved,repeat_plan.rows,repeat_plan.cols,&perm,&nr,repeat_plan.ip,&quiet,buf,out,&err);
        repeat_plan.ip[7]=refine;
        if(err){record("LOCAL_PROVIDER_ERROR error=%d",err);result=-1;break;}
        for(int k=0;k<nr;k++){
            const int q=which[k],index=patch.count;
            double *z=malloc(n*sizeof(double));
            if(!z){free(buf);return 0;}
            memcpy(z,out+n*k,n*sizeof(double));
            patch.z[index]=z;patch.id[index]=patch.use[q];patch.pos[q]=index;patch.count++;
        }
    }
    free(buf);return result;
}
static bool patch_substitute(double *x){
    const int r=patch.r;
    for(int k=0;k<r;k++){
        int p=patch.piv[k];
        const double t=x[k];x[k]=x[p];x[p]=t;
    }
    for(int i=0;i<r;i++)for(int j=0;j<i;j++)x[i]-=patch.lu[i][j]*x[j];
    for(int i=r-1;i>=0;i--){
        for(int j=i+1;j<r;j++)x[i]-=patch.lu[i][j]*x[j];
        x[i]/=patch.lu[i][i];
        if(!isfinite(x[i]))return false;
    }
    return true;
}
static bool patch_cholesky(double a[PATCH_MAX][PATCH_MAX]){
    for(int i=0;i<patch.r;i++)for(int j=0;j<=i;j++){
        double v=a[i][j];
        const double initial=fabs(v);
        for(int k=0;k<j;k++)v-=a[i][k]*a[j][k];
        if(!isfinite(v))return false;
        if(i==j){
            if(!(v>initial*1e-12))return false;
            a[i][j]=sqrt(v);
        } else a[i][j]=v/a[j][j];
    }
    return true;
}
/* With G=E^T A0^-1 E=LL^T, a positive-definite base must retain
   positive definiteness of I+L^T D L. Do not certify that by residual alone. */
static bool patch_inertia(void){
    const int r=patch.r;
    if(!patch_cholesky(patch.gram))return false;
    double (*tmp)[PATCH_MAX]=calloc(PATCH_MAX,sizeof(*tmp));
    if(!tmp)return false;
    for(int i=0;i<r;i++)for(int j=0;j<r;j++)
        for(int k=j;k<r;k++)tmp[i][j]+=patch.change[i][k]*patch.gram[k][j];
    for(int i=0;i<r;i++)for(int j=0;j<=i;j++){
        double v=i==j?1.0:0.0;
        for(int k=i;k<r;k++)v+=patch.gram[k][i]*tmp[k][j];
        /* Entries (k,i) are still needed, so use the separate temporary. */
        tmp[i][j]=v;
    }
    bool ok=patch_cholesky(tmp);free(tmp);return ok;
}
static bool patch_factor(void){
    const int r=patch.r;
    for(int i=0;i<r;i++)for(int j=0;j<r;j++){
        patch.gram[i][j]=patch.z[patch.pos[j]][patch.use[i]];
        if(!isfinite(patch.gram[i][j]))return false;
    }
    double norm=0;
    for(int i=0;i<r;i++){
        double row=0;
        for(int j=0;j<r;j++){
            double sum=i==j?1.0:0.0;
            for(int k=0;k<r;k++)sum+=patch.change[i][k]*patch.gram[k][j];
            patch.lu[i][j]=sum;row+=fabs(sum);
        }
        if(!isfinite(row))return false;
        norm=max_double(norm,row);
    }
    if(repeat_plan.actual_type==2 && !patch_inertia())return false;
    for(int k=0;k<r;k++){
        int p=k;
        for(int i=k+1;i<r;i++)if(fabs(patch.lu[i][k])>fabs(patch.lu[p][k]))p=i;
        if(!(fabs(patch.lu[p][k])>1e-12*max_double(norm,1.0)))return false;
        patch.piv[k]=p;
        if(p!=k)for(int j=0;j<r;j++){
            double v=patch.lu[p][j];patch.lu[p][j]=patch.lu[k][j];patch.lu[k][j]=v;
        }
        for(int i=k+1;i<r;i++){
            double v=patch.lu[i][k]/patch.lu[k][k];patch.lu[i][k]=v;
            for(int j=k+1;j<r;j++)patch.lu[i][j]-=v*patch.lu[k][j];
        }
    }
    double rows[PATCH_MAX]={0};
    for(int j=0;j<r;j++){
        double x[PATCH_MAX]={0};x[j]=1;
        if(!patch_substitute(x))return false;
        for(int i=0;i<r;i++)rows[i]+=fabs(x[i]);
    }
    double inverse=0;
    for(int i=0;i<r;i++)inverse=max_double(inverse,rows[i]);
    patch.cond=norm*inverse;
    return isfinite(patch.cond) && patch.cond<1e8 && inverse<1e8;
}
static int patch_apply(double *b,double *x,bool first){
    // A0^{-1}b is independent of the update. Only the first RHS, never
    // a residual vector, may reuse a bitwise equal or exactly opposite load.
    bool matched=false;
    if(first && repeat_plan.load && repeat_plan.saved && repeat_plan.numeric &&
       repeat_plan.same && !repeat_plan.tr && !repeat_plan.local_contact){
        const int p=repeat_plan.pivot;
        const double *old=repeat_plan.load;
        const bool reverse=old[p]==-b[p];
        matched=old[p]==b[p]||reverse;
        for(int i=0;matched && i<matrix.n;i++)if(old[i]!=(reverse?-b[i]:b[i]))matched=false;
        if(matched){
           for(int i=0;i<matrix.n;i++)x[i]=reverse?-old[matrix.n+i]:old[matrix.n+i];
           record("LOCAL_LOAD factor=%llu sign=%d",matrix.sequence,reverse?-1:1);
        }
    }
    if(!matched && repeat_call(33,repeat_plan.saved,b,x))return -1;
    double v[PATCH_MAX]={0};
    for(int i=0;i<patch.r;i++)for(int j=0;j<patch.r;j++)
        v[i]+=patch.change[i][j]*x[patch.use[j]];
    if(!patch_substitute(v))return 0;
    // One tile of x and one of z fit together in a small L1. Keep
    // the order of all nonzero updates for each row unchanged.
    for(int start=0;start<matrix.n;){
        int end=matrix.n-start>1024?start+1024:matrix.n;
        for(int j=0;j<patch.r;j++){
            const double *z=patch.z[patch.pos[j]];
            const double a=v[j];if(a==0.)continue;
            for(int k=start;k<end;k++)x[k]-=z[k]*a;
        }
        start=end;
    }
    return 1;
}
static int patch_solve(const Call *c){
    const ULONGLONG t=GetTickCount64();
    int status=patch_basis();
    if(status!=1)return status;
    if(!patch_factor()){
        record("LOCAL_REJECT factor=%llu reason=singular_inertia_or_condition",matrix.sequence);
        return 0;
    }
    const ULONGLONG setup=GetTickCount64()-t;
    if(!matrix.work)matrix.work=malloc((size_t)matrix.n*sizeof(double));
    if(!matrix.work)return 0;
    status=patch_apply(c->b,c->x,true);
    if(status!=1)return status;
    double relative=0;
    for(int k=0;k<=2;k++){
        if(adapt_verified(c,&relative) && repeat_plan.last_back<=8e-15){
            record("LOCAL_ACCEPT factor=%llu support=%d basis_added=%d basis_hits=%d condition=%.6g corrections=%d setup_ms=%llu total_ms=%llu",
                matrix.sequence,patch.r,patch.newcols,patch.r-patch.newcols,patch.cond,k,setup,GetTickCount64()-t);
            return 1;
        }
        if(k==2||!isfinite(relative)||relative>1e-4)break;
        double *dx=calloc((size_t)matrix.n,sizeof(double));
        if(!dx)return 0;
        status=patch_apply(matrix.work,dx,false);
        if(status==1)for(int j=0;j<matrix.n;j++)c->x[j]+=dx[j];
        free(dx);
        if(status!=1)return status;
    }
    record("LOCAL_REJECT factor=%llu reason=full_residual relative_rhs=%.12g",matrix.sequence,relative);
    return 0;
}

