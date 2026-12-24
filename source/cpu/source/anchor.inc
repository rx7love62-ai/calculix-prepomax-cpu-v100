/* Only the first system of a block-structured nonlinear contact sequence.
   Check every off-diagonal pair before packing an upper triangle. A full
   copy is retained for the ordinary verification and equality checks. */
static bool anchor_disabled;
static void triangle_clear(void)
{
    free(repeat_plan.tr); free(repeat_plan.tc); free(repeat_plan.tv);
    repeat_plan.tr=NULL; repeat_plan.tc=NULL; repeat_plan.tv=NULL;
}
static bool triangle_try(void)
{
    const int n=repeat_plan.n, nz=repeat_plan.nnz;
    if(anchor_disabled || !repeat_plan.wide || !repeat_plan.saved || n<75000 ||
       repeat_plan.local || repeat_plan.ip[55] || repeat_plan.ip[36] ||
       (repeat_plan.ip[1]!=2 && repeat_plan.ip[1]!=3) ||
       nz<n || ((nz-n)&1) || n%3 || repeat_plan.base!=1) return false;
    const int up=n+(nz-n)/2;
    const int *r=repeat_plan.rows,*c=repeat_plan.cols;
    const double *a=repeat_plan.saved;
    if((uint64_t)up*12+(uint64_t)n*16+1024*MIB>available_bytes(11)/4)return false;
    const ULONGLONG start=GetTickCount64();
    int *scan=malloc((size_t)n*sizeof(int));
    int *rows=malloc((size_t)(n+1)*sizeof(int));
    int *cols=malloc((size_t)up*sizeof(int));
    double *v=malloc((size_t)up*sizeof(double));
    int pos=0;
    double skew=0;
    if(!scan||!rows||!cols||!v)goto decline;
    for(int i=0;i<n;i++)scan[i]=r[i]-1;
    for(int i=0;i<n;i++){
        const int d=scan[i],end=r[i+1]-1;
        if(d>=end||c[d]!=i+1||!(a[d]>0.)||end-d>up-pos)goto decline;
        rows[i]=pos+1;
        cols[pos]=i+1;v[pos++]=a[d];
        for(int p=d+1;p<end;p++){
            int j=c[p]-1;
            if(j<=i||j>=n)goto decline;
            int q=scan[j]++;
            if(q>=r[j+1]-1||c[q]!=i+1)goto decline;
            const double error=fabs(a[p]-a[q]);
            if(error>0){
                const double ref=fmin(fabs(repeat_plan.row_scale[i]),fabs(repeat_plan.row_scale[j]));
                if(!(error<=3e-14*ref))goto decline;
                skew=max_double(skew,error/ref);
            }
            cols[pos]=c[p];v[pos++]=a[p];
        }
    }
    if(pos!=up)goto decline;
    rows[n]=pos+1;
    free(scan);
    repeat_plan.tr=rows; repeat_plan.tc=cols; repeat_plan.tv=v;
    repeat_plan.actual_type=2;
    repeat_plan.ip[9]=0;
    repeat_plan.ip[10]=repeat_plan.ip[12]=0;
    repeat_plan.ip[20]=0;repeat_plan.ip[23]=1;repeat_plan.ip[36]=-100;
    record("ANCHOR_TRIAL n=%d half=%d skew=%.6g ms=%llu",n,up,skew,GetTickCount64()-start);
    return true;
decline:
    free(scan);free(rows);free(cols);free(v);
    record("ANCHOR_GENERAL n=%d reason=structure_symmetry_or_budget",n);
    return false;
}
static uint64_t triangle_bytes(void){
    return repeat_plan.tr?((uint64_t)(repeat_plan.tr[repeat_plan.n]-1)*12+(uint64_t)(repeat_plan.n+1)*4):0;
}
