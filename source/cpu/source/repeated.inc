#include <float.h>
/* A private MKL context can retain the symbolic work between consecutive
   Newton systems. Never attach a private handle to CalculiX's caller-owned
   pt (cleared between matrices), or retain any pointers into its storage.
   Retain L/U only with owned FP64 values, unperturbed pivots and RAM headroom.
   This solver DLL runs in a one-job child process. */
typedef struct {
    void *pt[64];
    int ip[64], key[64], n, nnz, base, mt, threads, dynamic;
    int *rows,*cols,*tr,*tc;
    double *tv;
    double *row_scale,*load;
    int pivot;
    int actual_type, factors, permanent, symbolic;
    bool open, active, single;
    unsigned uses, misses;
    bool numeric, lazy, exact, experimental, same, smooth;
    double *saved, delta, last_back, saved_norm;
    bool wide,wide_pending,wide_failed;
    uint64_t wide_private,wide_working;
    bool local,force_local,local_contact,multi_update;
    ULONGLONG cost_ms,last_solve_ms;
} RepeatPlan;
static RepeatPlan repeat_plan;
static bool repeat_plan_blocked;
#include "anchor.inc"

static int repeat_call(int phase,const double *a,double *b,double *x)
{
    int one=1,perm=0,quiet=0,error=INT_MAX;
    double dummy=0;
    const ULONGLONG t=GetTickCount64();
    const bool packed=repeat_plan.tr!=NULL;
    if(packed)a=repeat_plan.tv;
    provider(repeat_plan.pt,&one,&one,&repeat_plan.actual_type,&phase,&repeat_plan.n,a?a:&dummy,
             packed?repeat_plan.tr:repeat_plan.rows,packed?repeat_plan.tc:repeat_plan.cols,&perm,&one,repeat_plan.ip,&quiet,b?b:&dummy,x?x:&dummy,&error);
    record("REPEAT_PHASE factor=%llu phase=%d error=%d elapsed_ms=%llu",
           matrix.sequence,phase,error,GetTickCount64()-t);
    if(phase==33 && !error && !repeat_plan.lazy)repeat_plan.last_solve_ms=GetTickCount64()-t;
    return error;
}
static void patch_release(void);
extern void global_release(void);
extern int global_mapped(int);
extern int global_cached(void);
// Discount only the measured increase in *both* committed and resident
// bytes since the first projection. Keep at least 60% of the original
// scratch forecast in addition to the OS reserve and 3 GiB margin.
static void wide_measure(uint64_t *commit,uint64_t *resident){
    PROCESS_MEMORY_COUNTERS_EX x={0};x.cb=sizeof(x);
    *commit=*resident=0;
    if(K32GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS *)&x,sizeof(x))){
        *commit=x.PrivateUsage;*resident=x.WorkingSetSize;
    }
}
static uint64_t wide_credit(void){
    if(!global_cached() || !repeat_plan.wide_private || !repeat_plan.wide_working)return 0;
    uint64_t c=0,r=0;wide_measure(&c,&r);
    return smaller((uint64_t)repeat_plan.n*4000,
        smaller(c>repeat_plan.wide_private?c-repeat_plan.wide_private:0,
                r>repeat_plan.wide_working?r-repeat_plan.wide_working:0));
}
extern int global_solve(Pardiso,int (*)(double*,double*),int,const int*,const int*,const double*,const double*,double*,double,int,double,int*,int*);
static int wide_apply(double *b,double *x){
    const int ir=repeat_plan.ip[7];repeat_plan.ip[7]=0;
    const int rc=repeat_call(33,repeat_plan.saved,b,x);
    repeat_plan.ip[7]=ir;return rc;
}
static void release_load(void);
static void repeat_drop(void)
{
    global_release();patch_release();
    if(repeat_plan.open && repeat_call(-1,repeat_plan.saved,NULL,NULL))
        fail(-1,"could not release the private symbolic analysis");
    release_load();triangle_clear();free(repeat_plan.saved);free(repeat_plan.rows);free(repeat_plan.cols);free(repeat_plan.row_scale);
    memset(&repeat_plan,0,sizeof(repeat_plan));
}
typedef enum {
    GENERAL_NONE, GENERAL_PARALLEL, GENERAL_PLAIN, GENERAL_PLAIN3,
    GENERAL_CHOL, GENERAL_BLOCK2, GENERAL_LDLT2
} GeneralTrial;
static GeneralTrial general_trial(const Call *c)
{
    wchar_t flag[32];
    const int *p=c->iparm;
    if(matrix.mtype==-2 && matrix.n>=75000 && effective_threads>=12 && (requested_order<0||requested_order==3) &&
       (p[1]==2||p[1]==3) && !p[10]&&!p[12]&&!p[33]&&!p[36]&&!p[55] &&
       read_env(L"CCX_CPU_CONTACT_SYMMETRIC",flag,32) && !wcscmp(flag,L"1"))
        return GENERAL_PLAIN3;
    const bool auto_hex=requested_order==3 && read_env(L"CCX_CPU_HEX_ORDER",flag,32) && !wcscmp(flag,L"1");
    if(matrix.mtype!=-2 || matrix.n<30000 || effective_threads<12 || (requested_order>=0&&!auto_hex) ||
       (p[1]!=2&&!(p[1]==3&&auto_hex)) || p[10] || p[12] || p[33] || p[36] || p[55] ||
       !read_env(L"CCX_CPU_GENERAL_POLICY",flag,32))return GENERAL_NONE;
    if(!wcscmp(flag,L"parallel"))return GENERAL_PARALLEL;
    if(!wcscmp(flag,L"plain"))return GENERAL_PLAIN;
    if(!wcscmp(flag,L"plain3"))return GENERAL_PLAIN3;
    if(!wcscmp(flag,L"chol"))return GENERAL_CHOL;
    if(!wcscmp(flag,L"block2"))return GENERAL_BLOCK2;
    if(!wcscmp(flag,L"ldlt2"))return GENERAL_LDLT2;
    return GENERAL_NONE;
}
static bool repeat_eligible(const Call *c)
{
    wchar_t flag[16];
    if(repeat_plan_blocked || wall_active || requested_mode!=AUTO || requested_mb || commit_limit_mb ||
       !fast_runtime || grid_requested || read_policy!=POLICY_DEFAULT || hybrid_enabled(c) ||
       *c->nrhs!=1 || matrix.n<10000 || budget_mb<=AUTO_LOW_CAPACITY_MIB ||
       (matrix.mtype!=1 && matrix.mtype!=11 && matrix.mtype!=-2) ||
       ((!read_env(L"CCX_CPU_REPEATED",flag,16) || wcscmp(flag,L"1")!=0) &&
        general_trial(c)==GENERAL_NONE)) return false;
    if(read_env(L"CCX_CPU_SYMBOLIC",flag,16) && !wcscmp(flag,L"off"))return false;
    return true;
}
static bool repeat_same(const Call *c,int nnz)
{
    return repeat_plan.open && repeat_plan.n==matrix.n && repeat_plan.mt==matrix.mtype &&
        repeat_plan.base==matrix.base && repeat_plan.nnz==nnz && repeat_plan.threads==effective_threads &&
        repeat_plan.dynamic==get_dynamic() && !memcmp(repeat_plan.key,c->iparm,sizeof(repeat_plan.key)) &&
        !memcmp(repeat_plan.rows,c->rows,(size_t)(repeat_plan.n+1)*sizeof(int)) &&
        !memcmp(repeat_plan.cols,c->columns,(size_t)nnz*sizeof(int));
}
static bool known_structure(const Call *c,int nnz,bool *same_values)
{
    repeat_plan.same=repeat_same(c,nnz);
    repeat_plan.exact=repeat_plan.same && repeat_plan.numeric && repeat_plan.saved &&
        !memcmp(repeat_plan.saved,c->values,(size_t)nnz*sizeof(double));
    *same_values=repeat_plan.exact;
    if(*same_values)matrix.matrix_norm=repeat_plan.saved_norm;
    return repeat_plan.same;
}
static bool repeat_scales(const Call *c,bool first)
{
    // Matching and scaling may use values during analysis. Rebuild on marked
    // changes of row magnitude or diagonal sign. Never rely on this heuristic
    // alone: the current FP64 equation is independently checked after solving.
    int large_changes=0;
    repeat_plan.delta=0.0;
    bool track=repeat_plan.numeric && repeat_plan.experimental && repeat_plan.misses==0 && repeat_plan.cost_ms>=150;
    if(repeat_plan.numeric){
        if(repeat_plan.exact)return true; /* Last factor passed the same checks. */
    }
    if(!track)repeat_plan.delta=-1;
    const double *fixed=repeat_plan.saved;
    for(int i=0;i<repeat_plan.n;++i) {
        double peak=0,diag=0;
        for(int k=repeat_plan.rows[i]-repeat_plan.base;k<repeat_plan.rows[i+1]-repeat_plan.base;++k){
            double a=c->values[k];
            if(repeat_plan.cols[k]-repeat_plan.base==i)diag=a;
            peak=max_double(peak,fabs(a));
        }
        if (peak==0 || diag==0 || fabs(diag)<peak*1e-8)return false;
        if(track) {
            double change=0.0;
            for(int k=repeat_plan.rows[i]-repeat_plan.base;k<repeat_plan.rows[i+1]-repeat_plan.base;++k)
                change=max_double(change,fabs(c->values[k]-fixed[k]));
            repeat_plan.delta=max_double(repeat_plan.delta,change/peak);
            if(repeat_plan.delta>(repeat_plan.smooth?0.012:0.002))track=false;
        }
        if(first) repeat_plan.row_scale[i]=copysign(peak,diag);
        else {
            const double ratio=copysign(peak,diag)/repeat_plan.row_scale[i];
            // A few near-interface rows can change sharply. Allow isolated
            // magnitude changes while bounding both extent and severity.
            if(!(ratio>=1.0/256 && ratio<=256))return false;
            if((ratio<0.125 || ratio>8.0) && ++large_changes>repeat_plan.n/100)return false;
        }
    }
    return true;
}
#include "adaptive.inc"
#include "load_scale.inc"
#include "local.inc"
static bool repeat_factor(const Call *c)
{
    if(!repeat_eligible(c)){repeat_drop();return false;}
    const int nnz=c->rows[matrix.n]-matrix.base;
    const uint64_t bytes=(uint64_t)nnz*4+(uint64_t)matrix.n*12+4;
    const ULONGLONG check=GetTickCount64();
    bool reuse=repeat_plan.same;
    if(reuse && (!repeat_scales(c,false) ||
        (repeat_plan.uses>=16 && !repeat_plan.exact)))reuse=false;
    if(!reuse){
        if(repeat_plan.open)record("REPEAT_INVALIDATE factor=%llu reason=pattern_controls_or_scale",matrix.sequence);
        repeat_drop();
        if(bytes>=available_bytes(11)/6)return false;
        repeat_plan.rows=malloc((size_t)(matrix.n+1)*sizeof(int));
        repeat_plan.cols=malloc((size_t)nnz*sizeof(int));
        repeat_plan.row_scale=malloc((size_t)matrix.n*sizeof(double));
        if(!repeat_plan.rows||!repeat_plan.cols||!repeat_plan.row_scale){repeat_drop();return false;}
        repeat_plan.n=matrix.n;repeat_plan.nnz=nnz;repeat_plan.mt=matrix.mtype;repeat_plan.base=matrix.base;
        repeat_plan.threads=effective_threads;repeat_plan.dynamic=get_dynamic();
        memcpy(repeat_plan.rows,c->rows,(size_t)(matrix.n+1)*sizeof(int));
        memcpy(repeat_plan.cols,c->columns,(size_t)nnz*sizeof(int));
        if(!repeat_scales(c,true)){repeat_drop();return false;}
        memcpy(repeat_plan.key,c->iparm,sizeof(repeat_plan.key));
        memcpy(repeat_plan.ip,c->iparm,sizeof(repeat_plan.ip));
        repeat_plan.ip[17]=-1;repeat_plan.ip[59]=INCORE;
        wchar_t f[32];
        repeat_plan.multi_update=read_env(L"CCX_CPU_MULTI_UPDATE",f,32) && !wcscmp(f,L"1");
        repeat_plan.local_contact=read_env(L"CCX_CPU_LOCAL_CONTACT",f,32) && !wcscmp(f,L"1");
        repeat_plan.force_local=read_env(L"CCX_CPU_LOCAL",f,32) && !wcscmp(f,L"force");
        repeat_plan.local=repeat_plan.force_local || (read_env(L"CCX_CPU_LOCAL_ENABLED",f,32) &&
            !wcscmp(f,L"1") && !(read_env(L"CCX_CPU_LOCAL",f,32) && !wcscmp(f,L"off")));
        repeat_plan.actual_type=repeat_plan.mt;
        repeat_plan.wide=repeat_plan.mt==1 && matrix.base==1 && global_mapped(matrix.n) &&
            read_env(L"CCX_CPU_GLOBAL",f,32) && !wcscmp(f,L"on") &&
            (uint64_t)matrix.n*10000+2048*MIB<available_bytes(11)/2;
        if(repeat_plan.wide)record("GLOBAL_READY factor=%llu n=%d",matrix.sequence,matrix.n);
        const GeneralTrial trial=general_trial(c);
        if(trial!=GENERAL_NONE){
            repeat_plan.single=!read_env(L"CCX_CPU_REPEATED",f,32) || wcscmp(f,L"1")!=0;
            const bool pos=trial!=GENERAL_PARALLEL && trial!=GENERAL_LDLT2;
            const bool block=trial==GENERAL_CHOL || trial==GENERAL_BLOCK2 || trial==GENERAL_LDLT2;
            if(pos){
                repeat_plan.actual_type=2;
                repeat_plan.ip[9]=repeat_plan.ip[20]=0;
            }
            repeat_plan.ip[1]=(trial==GENERAL_PARALLEL || trial==GENERAL_PLAIN3 || trial==GENERAL_CHOL)?3:2;
            repeat_plan.ip[23]=block?1:0;
            repeat_plan.ip[36]=block?-100:0;
            record("GENERAL_FP64 factor=%llu trial=%d mtype=%d order=%d storage=%d two_level=%d single=%d",
               matrix.sequence,(int)trial,repeat_plan.actual_type,repeat_plan.ip[1],repeat_plan.ip[36],
               repeat_plan.ip[23],(int)repeat_plan.single);
        }else if(repeat_plan.mt==-2 && repeat_plan.ip[10]==0 && repeat_plan.ip[12]==0 &&
           repeat_plan.ip[55]==0 && (repeat_plan.ip[1]==2 || repeat_plan.ip[1]==3) &&
           read_env(L"CCX_CPU_SHARED_SPD",f,32) && !wcscmp(f,L"1")){
            repeat_plan.actual_type=2;
            repeat_plan.ip[20]=0;
            repeat_plan.ip[9]=0;
            repeat_plan.ip[23]=1;
            repeat_plan.ip[36]=-100;
            if(requested_order<0 && effective_threads>=12)repeat_plan.ip[1]=3;
            record("SHARED_FP64 factor=%llu order=%d storage=%d",matrix.sequence,repeat_plan.ip[1],repeat_plan.ip[36]);
        }
        repeat_plan.experimental=repeat_plan.actual_type==-2 && read_env(L"CCX_CPU_ADAPTIVE",f,32) && !wcscmp(f,L"experimental");
        repeat_plan.smooth=trial!=GENERAL_NONE && repeat_plan.actual_type==2 &&
              read_env(L"CCX_CPU_SMOOTH_POLICY",f,32) && !wcscmp(f,L"1");
        if(repeat_plan.smooth)repeat_plan.experimental=true;
        if(repeat_plan.mt==-2 && !repeat_plan.ip[10] && !repeat_plan.ip[12] && !repeat_plan.ip[55] &&
           (repeat_plan.ip[1]==2 || repeat_plan.ip[1]==3) && effective_threads>=8 &&
           (read_env(L"CCX_CPU_BLOCK_FP64",f,32) && !wcscmp(f,L"on"))){
            repeat_plan.ip[36]=-100;
            repeat_plan.ip[23]=1;
            record("REPEAT_BLOCK factor=%llu mode=vbsr100 two_level=1",matrix.sequence);
        }
    }
    record("REPEAT_PATTERN factor=%llu reused=%d snapshot_bytes=%llu check_ms=%llu",
           matrix.sequence,reuse,bytes,GetTickCount64()-check);
    if(!reuse){
        repeat_plan.open=true;
        wchar_t mode[16];
        const bool multi=read_env(L"CCX_CPU_REPEAT_LOADS",mode,16) && !wcscmp(mode,L"1");
        if((multi || repeat_plan.experimental || repeat_plan.local || repeat_plan.wide) && adapt_capacity(false)) repeat_plan.saved=malloc((size_t)nnz*sizeof(double));
        if(repeat_plan.saved)memcpy(repeat_plan.saved,c->values,(size_t)nnz*sizeof(double));
        triangle_try();
        if(repeat_call(11,adapt_values(c),NULL,NULL))goto retry;
        const uint64_t wide_hold=triangle_bytes()+((uint64_t)repeat_plan.ip[15]+repeat_plan.ip[16])*KIB+
            (uint64_t)nnz*12+(uint64_t)matrix.n*10036+3072*MIB;
        if(repeat_plan.wide && (wide_hold>=budget_mb*MIB || wide_hold>available_bytes(22))){
            record("GLOBAL_SKIP reason=combined_memory");
            goto retry;

        }
        repeat_plan.symbolic=repeat_plan.ip[14];repeat_plan.permanent=repeat_plan.ip[15];repeat_plan.factors=repeat_plan.ip[16];
    }
    if(repeat_plan.saved && !adapt_capacity(true)){
        record("ADAPT_SKIP reason=capacity");
        repeat_drop();repeat_plan_blocked=true;return false;
    }
    const bool changed_patch=patch_scan(c);
    repeat_plan.wide_pending=repeat_plan.wide && !repeat_plan.wide_failed &&
        repeat_plan.numeric && repeat_plan.same && !repeat_plan.exact && !changed_patch &&
        global_mapped(matrix.n) && repeat_plan.cost_ms>=150 &&
        (uint64_t)matrix.n*10000+3072*MIB-wide_credit()<available_bytes(22);
    repeat_plan.lazy=repeat_plan.numeric && (repeat_plan.exact || changed_patch || repeat_plan.wide_pending ||
        (repeat_plan.experimental && repeat_plan.misses<1 && repeat_plan.delta>0.0 &&
         repeat_plan.delta<=(repeat_plan.smooth?0.012:0.002) && repeat_plan.cost_ms>=150));
    // Never use a packed anchor as a direct solve for changed coefficients.
    if(repeat_plan.tr && repeat_plan.uses && !repeat_plan.lazy)goto retry;
    if(repeat_plan.numeric && !repeat_plan.lazy && !adapt_discard())goto retry;
    if(repeat_plan.symbolic<=0 || repeat_plan.permanent<=0 || repeat_plan.factors<=0 ||
       repeat_plan.ip[17]<=0 || larger((uint64_t)repeat_plan.symbolic,(uint64_t)repeat_plan.permanent+repeat_plan.factors)*KIB+bytes>=budget_mb*MIB ||
       (!repeat_plan.lazy && (uint64_t)repeat_plan.factors*KIB+512*MIB>=available_bytes(22)))goto retry;
    record("ADAPT_PLAN factor=%llu owned=%d pending=%d max_change_seen=%.8g numeric_kib=%d",matrix.sequence,
           repeat_plan.saved!=NULL,repeat_plan.lazy,repeat_plan.delta,repeat_plan.factors);
    if(!repeat_plan.lazy && !adapt_factor(c))goto retry;
    if(repeat_plan.uses<16)repeat_plan.uses++;
    repeat_plan.active=true;
    matrix.mode=INCORE;
    c->iparm[59]=INCORE;
    if(c->iparm[17]<0)c->iparm[17]=repeat_plan.ip[17];
    *c->error=0;
    return true;
retry:
    if(repeat_plan.tr){
        record("ANCHOR_REBASE factor=%llu reason=discard_or_provider",matrix.sequence);
        repeat_drop();anchor_disabled=true;
        return repeat_factor(c);
    }
    record("REPEAT_FALLBACK stage=factor pivot_changes=%d",repeat_plan.ip[13]);
    repeat_drop();repeat_plan_blocked=true;
    return false;
}
static void repeat_release(const Call *c)
{
    repeat_plan.active=false;
    if(repeat_plan.single || !matrix.solves || (uint64_t)repeat_plan.permanent*KIB>available_bytes(22)/4){
        repeat_drop();return;
    }
    if(repeat_plan.numeric){
        if(!adapt_capacity(true)){
            // Shed numeric storage first. If only the small symbolic plan
            // still fits, the next direct solve can avoid a full reorder.
            const uint64_t keep=((uint64_t)repeat_plan.permanent)*KIB+
                (uint64_t)repeat_plan.nnz*12+(uint64_t)repeat_plan.n*12+4;
            if(!repeat_plan.wide || repeat_plan.tr || keep+2048*MIB>available_bytes(22) || !adapt_discard()){
                repeat_drop();
            }else record("GLOBAL_MEMORY symbolic_only=1");
        }
        return;
    }
    if(repeat_call(0,c->values,NULL,NULL)){
        repeat_drop();repeat_plan_blocked=true;
    }
}
/* A large displacement/force ratio can cause cancellation in scalar
   accumulation. Require both the independent scalar backward error and a
   compensated residual of the actual rounded double solution. Never use a
   residual that belongs to a previous step or to an extended-precision x. */
// An accurately solved linear load case can miss the RHS test at a few
// equations after final FP64 rounding. Try only adjacent representable x's.
// The complete current equation must still pass *both* original tests.
extern int balanced_round(int,int,const int*,const int*,const double*,double*,double*,double,int);
static bool polish_rounding(const Call *c,Compensate *evaluate,double *tmp,double bn,double rn)
{
    wchar_t f[32];
    if(repeat_plan.actual_type!=2 || matrix.mtype!=-2 || repeat_plan.tr ||
       repeat_plan.local_contact || !(bn>0.) || !isfinite(bn) ||
       !(rn/bn>1.e-10 && rn/bn<=1.e-9) ||
       !read_env(L"CCX_CPU_REPEAT_LOADS",f,32) || wcscmp(f,L"1") ||
       (read_env(L"CCX_CPU_POLISH",f,32) && wcscmp(f,L"on")))return false;
    const ULONGLONG start=GetTickCount64();
    const double first=rn;
    if((uint64_t)matrix.n*12+32*MIB>available_bytes(33)/4)return false;
    for(int k=1;k<=2;k++){
        int changed=balanced_round(matrix.n,matrix.base,c->rows,c->columns,c->values,c->x,
                                   matrix.work,bn*1.e-10,k-1);
        if(!changed)return false;
        evaluate(matrix.n,matrix.base,c->rows,c->columns,c->values,c->b,c->x,matrix.work,tmp);
        rn=0.;
        for(int i=0;i<matrix.n;i++){
            if(!isfinite(matrix.work[i]))return false;
            rn=max_double(rn,fabs(matrix.work[i]));
        }
        record("ROUNDING factor=%llu pass=%d changed=%d relative_rhs=%.17g ms=%llu",
               matrix.sequence,k,changed,rn/bn,GetTickCount64()-start);
        if(rn/bn<=1.e-10){
            const double back=residual(c,c->b,c->x);
            if(!isfinite(back) || back>1.e-13)return false;
            repeat_plan.last_back=back;
            record("ROUNDING_ACCEPT factor=%llu backward=%.17g relative_rhs=%.17g",
                   matrix.sequence,back,rn/bn);
            return true;
        }
        if(rn>first*2. || GetTickCount64()-start>2000)return false;
    }
    return false;
}
static bool verify_direct(const Call *c)
{
    double rel=0;
    if(adapt_verified(c,&rel)){
        if(repeat_plan.tr && repeat_plan.last_back>8e-15)return false;
        if(repeat_plan.tr)record("ANCHOR_VERIFIED factor=%llu full_residual=%.12g",matrix.sequence,rel);
        return true;
    }
    const size_t bytes=(size_t)matrix.n*sizeof(double);
    if(matrix.mtype!=-2 || !isfinite(rel) || rel<=1e-10 ||
       !isfinite(repeat_plan.last_back) || repeat_plan.last_back>1e-13 ||
       bytes>=available_bytes(33)/2)return false;
    double *tmp=malloc(bytes);
    if(!tmp)return false;
    const int ir=repeat_plan.ip[7];
    repeat_plan.ip[7]=0;
    bool pass=false;
    Compensate *evaluate=!strcmp(wall_isa(),"AVX2")?compensate_avx:compensate_sse;
    for(int step=0;step<=1;step++){
        evaluate(matrix.n,matrix.base,c->rows,c->columns,c->values,c->b,c->x,matrix.work,tmp);
        double rn=0,bn=0;
        for(int i=0;i<matrix.n;i++){
            if(!isfinite(matrix.work[i])){rn=INFINITY;break;}
            rn=max_double(rn,fabs(matrix.work[i]));
            bn=max_double(bn,fabs(c->b[i]));
        }
        if(!(bn>0) || !isfinite(rn))break;
        record("REPEAT_COMPENSATED factor=%llu correction=%d relative_rhs=%.17g",matrix.sequence,step,rn/bn);
        if(rn/bn<=1e-10 && repeat_plan.last_back<=1e-13){pass=true;break;}
        if(step && polish_rounding(c,evaluate,tmp,bn,rn)){pass=true;break;}
        if(step || repeat_call(33,adapt_values(c),matrix.work,tmp))break;
        for(int i=0;i<matrix.n;i++)c->x[i]+=tmp[i];
        if(adapt_verified(c,&rel)){pass=true;break;}
        if(!isfinite(rel) || !isfinite(repeat_plan.last_back) || repeat_plan.last_back>1e-13)break;
    }
    repeat_plan.ip[7]=ir;free(tmp);
    return pass;
}
static bool repeat_solve(const Call *c)
{
    if(*c->nrhs!=1)return false;
    if(repeat_plan.lazy){
        if(repeat_plan.exact){
            if(load_image(c))return true;
            if(repeat_call(33,repeat_plan.saved,c->b,c->x))return false;
            if(!verify_direct(c))return false;
            remember_load(c);
            record("ADAPT_HIT factor=%llu mode=exact corrections=0",matrix.sequence);
            return true;
        }
        const bool partial=patch.ready;
        int accepted=0;
        if(repeat_plan.wide_pending){
            int steps=0,coarse=0;
            const ULONGLONG start=GetTickCount64();
            if(!global_cached())wide_measure(&repeat_plan.wide_private,&repeat_plan.wide_working);
            accepted=global_solve(provider,wide_apply,matrix.n,c->rows,c->columns,c->values,c->b,c->x,
                matrix.matrix_norm,effective_threads,5.0+(double)repeat_plan.cost_ms*.002,&steps,&coarse);
            double rel=-1;
            if(accepted>0 && (!adapt_verified(c,&rel)||repeat_plan.last_back>8e-15))accepted=0;
            record("GLOBAL_%s factor=%llu coarse_n=%d steps=%d elapsed_ms=%llu relative=%.12g",
                  accepted>0?"ACCEPT":"REJECT",matrix.sequence,coarse,steps,GetTickCount64()-start,rel);
            if(accepted<=0)repeat_plan.wide_failed=true;
        }else accepted=partial?patch_solve(c):adapt_correct(c);
        if(accepted>0)return true;
        if(accepted<0 || repeat_plan.tr)return false;
        if(!partial)repeat_plan.misses++;
        if(!repeat_plan.wide_pending)record(partial?"LOCAL_REFACTOR factor=%llu":"ADAPT_REFACTOR factor=%llu",matrix.sequence);
        if(!adapt_discard() || (uint64_t)repeat_plan.factors*KIB+512*MIB>=available_bytes(22) ||
           !adapt_factor(c))return false;
        memset(c->x,0,(size_t)matrix.n*sizeof(double));
    }
    if(repeat_call(33,adapt_values(c),c->b,c->x))return false;
    if(!verify_direct(c))return false;
    remember_load(c);
    return true;
}
