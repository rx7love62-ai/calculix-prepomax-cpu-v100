/* Fixed FP64 factors are a preconditioner only. No changes to nonlinear
   iterations, tangents, material laws, convergence checks or caller's b. */
static double residual(const Call *c,const double *b,const double *x);
static bool adapt_capacity(bool analyzed)
{
    wchar_t flag[32];
    if(read_env(L"CCX_CPU_ADAPTIVE",flag,32) && wcscmp(flag,L"off")==0)return false;
    uint64_t snapshot=(uint64_t)repeat_plan.nnz*8+(uint64_t)repeat_plan.n*24;
    snapshot+=triangle_bytes()+(repeat_plan.load?(uint64_t)repeat_plan.n*16:0);
    uint64_t headroom=available_bytes(22);
    // Resident numerical factors already reduce ullAvailPhys and commit.
    // Count them in the job budget, never again as a future allocation.
    if(repeat_plan.wide && repeat_plan.numeric && analyzed){
        const uint64_t resident=((uint64_t)repeat_plan.permanent+repeat_plan.factors)*KIB+
            snapshot+(uint64_t)repeat_plan.nnz*4+(uint64_t)repeat_plan.n*12+4;
        const uint64_t allowance=(uint64_t)repeat_plan.n*10000+1024*MIB;
        const uint64_t credit=wide_credit();
        const uint64_t more=allowance+2048*MIB-credit;
        const bool keep=resident+allowance<budget_mb*MIB && headroom>more;
        record("GLOBAL_MEMORY keep=%d available_mib=%llu planned_mib=%llu resident_credit_mib=%llu",
               keep,headroom/MIB,more/MIB,credit/MIB);
        return keep;
    }
    if(snapshot>headroom/10)return false;
    if(!analyzed)return true;
    const uint64_t factors=(uint64_t)repeat_plan.factors*KIB;
    const uint64_t other=(uint64_t)repeat_plan.permanent*KIB+snapshot+(uint64_t)repeat_plan.nnz*4+(uint64_t)repeat_plan.n*12+4;
    return factors<headroom/3 && factors+other<budget_mb*MIB && headroom>1024*MIB;
}
static const double *adapt_values(const Call *c)
{
    return repeat_plan.saved ? repeat_plan.saved:c->values;
}
static bool adapt_discard(void)
{
    if(repeat_call(0,repeat_plan.saved,NULL,NULL))return false;
    release_load();global_release();patch_release();repeat_plan.last_solve_ms=0;
    repeat_plan.numeric=false;
    repeat_plan.lazy=false;
    return true;
}
static bool adapt_factor(const Call *c)
{
    if(repeat_plan.saved && repeat_plan.uses)
        memcpy(repeat_plan.saved,c->values,(size_t)repeat_plan.nnz*sizeof(double));
    const ULONGLONG start=GetTickCount64();
    if(repeat_call(22,adapt_values(c),NULL,NULL) || repeat_plan.ip[13]!=0 ||
       (repeat_plan.actual_type==2 && repeat_plan.ip[29]!=0))return false;
    repeat_plan.cost_ms=GetTickCount64()-start;
    repeat_plan.numeric=repeat_plan.saved!=NULL;
    repeat_plan.saved_norm=matrix.matrix_norm;
    return true;
}
static bool adapt_verified(const Call *c,double *rel)
{
    double bn=0,xn=0;
    for(int j=0;j<matrix.n;++j){bn=max_double(bn,fabs(c->b[j]));xn=max_double(xn,fabs(c->x[j]));}
    const double back=residual(c,c->b,c->x);
    *rel=bn>0?back*((matrix.matrix_norm*xn+bn)/bn):(xn==0?0:INFINITY);
    repeat_plan.last_back=back;
    record("REPEAT_VALIDATION factor=%llu backward=%.17g relative_rhs=%.17g",matrix.sequence,back,*rel);
    return isfinite(back) && back<=1e-13 && isfinite(*rel) && *rel<=1e-10;
}
static int adapt_correct(const Call *c)
{
    const ULONGLONG start=GetTickCount64();
    const size_t bytes=(size_t)matrix.n*sizeof(double);
    if(!matrix.work)matrix.work=malloc(bytes);
    if(!matrix.work)return 0;
    double *dx=malloc(bytes);
    if(!dx)return 0;
    int result=0;
    const int ir=repeat_plan.ip[7];
    repeat_plan.ip[7]=0;
    /* Experimental mode only. Independently excite unloaded components.
       This screen cannot prove nonsingularity and is never used in normal mode. */
    double *probe=malloc(bytes);
    if(!probe){repeat_plan.ip[7]=ir;free(dx);return 0;}
    uint32_t state=0x9175b47bU;
    for(int j=0;j<matrix.n;++j){
        state^=state<<13;state^=state>>17;state^=state<<5;
        probe[j]=0.5+(double)state/4294967296.0;
    }
    if(repeat_call(33,repeat_plan.saved,probe,dx)){
        free(probe);free(dx);repeat_plan.ip[7]=ir;return -1;
    }
    double error=residual(c,probe,dx),worst=0;
    for(int j=0;j<matrix.n;++j)worst=max_double(worst,fabs(matrix.work[j]));
    free(probe);
    record("ADAPT_PROBE factor=%llu mismatch=%.10g",matrix.sequence,worst);
    if(!isfinite(error) || !isfinite(worst) || worst>=0.25){
        free(dx);repeat_plan.ip[7]=ir;return 0;
    }
    double prev=INFINITY;
    for(int k=0;k<=(repeat_plan.smooth?6:4);k++){
        if(repeat_call(33,repeat_plan.saved,k?matrix.work:c->b,k?dx:c->x)){result=-1;break;}
        double step=0,peak=0;
        if(k)for(int j=0;j<matrix.n;j++){
            c->x[j]+=dx[j];
            peak=max_double(peak,fabs(c->x[j]));
            step=max_double(step,fabs(dx[j]));
        }
        double rel=0;
        bool good=adapt_verified(c,&rel);
        // The least-squares scalar is useful if the whole RHS is aligned.
        // Restore a full, freshly evaluated residual before the next correction.
        if(repeat_plan.smooth && !k && !good && isfinite(rel) && rel<.05){
            double ab=0,aa=0,bb=0;
            for(int j=0;j<matrix.n;j++){
                const double r=matrix.work[j],ax=c->b[j]-r;
                ab+=r*ax;aa+=ax*ax;bb+=r*r;
            }
            if(aa>0 && bb>0 && isfinite(aa) && isfinite(bb) && isfinite(ab) &&
               fabs(ab)>.997*sqrt(aa)*sqrt(bb) && fabs(ab)<.05*aa){
                const double scale=1.+ab/aa;
                for(int j=0;j<matrix.n;j++)c->x[j]*=scale;
                good=adapt_verified(c,&rel);
                record("SMOOTH_SCALE factor=%llu ratio=%.17g relative_rhs=%.17g",matrix.sequence,scale,rel);
            }
        }
        record("ADAPT_ATTEMPT factor=%llu k=%d change=%.9g update=%.9g rel=%.12g ms=%llu",
               matrix.sequence,k,repeat_plan.delta,peak?step/peak:0,rel,GetTickCount64()-start);
        if(good && repeat_plan.last_back<=8e-15 && k && step<=peak*1e-8 && peak>0){
            record("ADAPT_HIT factor=%llu mode=corrected corrections=%d",matrix.sequence,k);
            result=1;break;
        }
        if(!isfinite(rel) || (k && !good && rel>prev*0.10) ||
           GetTickCount64()-start>repeat_plan.cost_ms/(repeat_plan.smooth?2:4))break;
        prev=rel;
    }
    repeat_plan.ip[7]=ir;
    free(dx);
    return result;
}
