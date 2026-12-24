/* SPDX-License-Identifier: GPL-2.0-only
 * Pre-factorization decision for a checked static solve. Inputs point into the
 * current synchronous linstatic call. This diagnostic never supplies a solution. */
typedef struct {
    int nk, stride, n;
    const int *dof;
    const double *co,*rhs;
} PrecisionContext;
static __declspec(thread) PrecisionContext preview;
__declspec(dllexport) void __cdecl ccx_preview_context(int nk,int mt,int n,
       const int *dof,const double *co,const double *rhs)
{
    preview=(PrecisionContext){nk,mt,n,dof,co,rhs};
}
typedef struct { double x,y,z; } Vec3p;
typedef struct { double a,b; } TrialPair;
static Vec3p pvsub(Vec3p a,Vec3p b) {return (Vec3p){a.x-b.x,a.y-b.y,a.z-b.z};}
static Vec3p pvmul(Vec3p a,double s) {return (Vec3p){a.x*s,a.y*s,a.z*s};}
static double pvdot(Vec3p a,Vec3p b) {return a.x*b.x+a.y*b.y+a.z*b.z;}
static Vec3p pvcross(Vec3p a,Vec3p b) {return (Vec3p){a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};}
static Vec3p pvpoint(const PrecisionContext *p,int i) {
    const double *v=p->co+3*(size_t)i;
    return (Vec3p){v[0],v[1],v[2]};
}
static const int *pvmap(const PrecisionContext *p,int i) {
    return p->dof+(size_t)p->stride*i+1;
}
static int pvmoving(const PrecisionContext *p,int i) {
    const int *v=pvmap(p,i);
    return (v[0]>0)+(v[1]>0)+(v[2]>0);
}
static void pvsum(double *sum,double *err,double x) {
    double y=x-*err,t=*sum+y;
    *err=(t-*sum)-y;
    *sum=t;
}
/* The clamp defines a local frame independent of node order and world axes.
 * Reject partial constraints, incomplete equation maps and two-sided spans. */
static const char *precision_trial(const PrecisionContext *p,const Call *c,TrialPair *v,
                                  double *ritz,double *amp,double *coupling)
{
    int fixed=0;
    Vec3p center={0},axis={0},d={0};
    for(int i=0;i<p->nk;i++) {
        const int moving=pvmoving(p,i);
        if(moving==3)continue;
        if(moving)return "partial_support";
        const int *bcs=pvmap(p,i);
        /* mastruct encodes an SPC using a negative even integer. Inactive
           or missing nodes are not a support plane. Fail closed on uncertainty. */
        for(int k=0;k<3;k++)if(bcs[k]>=0||bcs[k]%2!=0)return "unclassified_support";
        const Vec3p a=pvpoint(p,i);
        ++fixed;
        center=pvsub(center,pvmul(pvsub(center,a),1.0/fixed));
    }
    if(fixed<3||(int64_t)(p->nk-fixed)*3!=p->n)return "fixed_map";
    double rmaxsq=0,area=0;
    for(int i=0;i<p->nk;i++)if(!pvmoving(p,i)) {
        Vec3p a=pvsub(pvpoint(p,i),center);
        double r=pvdot(a,a);
        if(r>rmaxsq) {d=a;rmaxsq=r;}
    }
    if(!(rmaxsq>0&&isfinite(rmaxsq)))return "support_radius";
    d=pvmul(d,1/sqrt(rmaxsq));
    for(int i=0;i<p->nk;i++)if(!pvmoving(p,i)) {
        Vec3p a=pvcross(d,pvsub(pvpoint(p,i),center));
        double r=pvdot(a,a);
        if(r>area) {axis=a;area=r;}
    }
    if(!(area>rmaxsq*1e-14&&isfinite(area)))return "collinear";
    axis=pvmul(axis,1/sqrt(area));
    double lo=0,hi=0;
    for(int i=0;i<p->nk;i++) {
        double u=pvdot(pvsub(pvpoint(p,i),center),axis);
        if(!isfinite(u))return "coordinates";
        if(!pvmoving(p,i)&&fabs(u)>1e-6*sqrt(rmaxsq))return "support_not_planar";
        if(u>hi)hi=u;
        if(u<lo)lo=u;
    }
    double len=max_double(hi,-lo);
    if(!(len>0)||fmin(hi,-lo)>len*1e-6)return "two_sided";
    if(-lo>hi)axis=pvmul(axis,-1.0);
    const Vec3p d2=pvcross(axis,d);
    for(int i=0;i<p->n;i++)v[i].a=NAN;
    double bn=0;
    for(int i=0;i<p->nk;i++)if(pvmoving(p,i)) {
        const Vec3p pt=pvmul(pvsub(pvpoint(p,i),center),1.0/len);
        const double t=pvdot(pt,axis),w=t*t*(3-t)*.5,g=1.5*t*(2-t);
        const Vec3p a=pvsub(pvmul(d,w),pvmul(axis,g*pvdot(pt,d)));
        const Vec3p b=pvsub(pvmul(d2,w),pvmul(axis,g*pvdot(pt,d2)));
        const TrialPair triplet[3]={{a.x,b.x},{a.y,b.y},{a.z,b.z}};
        const int *id=pvmap(p,i);
        for(int j=0;j<3;j++){
            if(id[j]<1||id[j]>p->n)return "equation_range";
            const int k=id[j]-1;
            if(!isnan(v[k].a)||!isfinite(triplet[j].a)||!isfinite(triplet[j].b)||
               !isfinite(p->rhs[k]))return "equation_data";
            v[k]=triplet[j];
            bn=max_double(bn,fabs(p->rhs[k]));
        }
    }
    if(!(bn>0&&isfinite(bn)))return "zero_load";
    double f0=0,f1=0,fabsum=0;
    for(int i=0;i<p->n;i++) {
        double z=p->rhs[i]/bn;
        f0+=z*v[i].a;f1+=z*v[i].b;fabsum+=fabs(z);
    }
    *coupling=hypot(f0,f1)/fabsum;
    if(!isfinite(*coupling)||*coupling<1e-5)return "weak_projection";
    /* Symmetric upper CSR. Form Q=V'KV and D=V'diag(K)V together. */
    double q0=0,q1=0,q2=0,d0=0,d1=0,dd=0,e0=0,e1=0,e2=0;
    for(int i=0;i<p->n;i++){
        const int first=c->rows[i]-matrix.base,end=c->rows[i+1]-matrix.base;
        if(first>=end||c->columns[first]-matrix.base!=i||!(c->values[first]>0))return "diagonal";
        const double h=c->values[first],a=v[i].a,b=v[i].b;
        double ab=0,bb=0;
        for(int k=first+1;k<end;k++) {
            const int j=c->columns[k]-matrix.base;
            ab+=c->values[k]*v[j].a;bb+=c->values[k]*v[j].b;
        }
        d0+=h*a*a;d1+=h*a*b;dd+=h*b*b;
        pvsum(&q0,&e0,a*(h*a+2*ab));
        pvsum(&q1,&e1,a*(h*b+bb)+b*ab);
        pvsum(&q2,&e2,b*(h*b+2*bb));
    }
    if(!(q0>0&&q2>0&&d0>0&&dd>0))return "projected_diagonal";
    const double scale=max_double(d0,dd);
    d0/=scale;dd/=scale;d1/=scale;q0/=scale;q1/=scale;q2/=scale;
    const double det=q0*q2-q1*q1,detd=d0*dd-d1*d1;
    const double tr=q0*dd+q2*d0-2*q1*d1;
    if(!(det>q0*q2*1e-12&&detd>d0*dd*1e-12&&tr>0))return "projected_singular";
    *ritz=2*det/(tr+sqrt(fmax(0,tr*tr-4*det*detd)));
    const double u0=(q2*f0-q1*f1)/det,u1=(q0*f1-q1*f0)/det;
    *amp=(matrix.matrix_norm/scale)*hypot(u0,u1);
    if(!isfinite(*amp)||!isfinite(*ritz)||!(*ritz>0))return "range";
    return NULL;
}
static bool choose_direct_before_factor(const Call *c) {
    wchar_t mode[24];
    if(read_env(L"CCX_CPU_PRECISION",mode,24)&&wcscmp(mode,L"auto")!=0)return false;
    PrecisionContext p=preview;
    if(!p.co||!p.rhs||!p.dof||p.n!=matrix.n||p.nk<4||p.stride<4||p.stride>16){
        record("PRECISION_PRECHECK decision=default reason=no_context");return false;
    }
    LARGE_INTEGER t0,t1,freq;
    QueryPerformanceFrequency(&freq);QueryPerformanceCounter(&t0);
    uint64_t bytes=(uint64_t)p.n*sizeof(TrialPair);
    const uint64_t freebytes=available_bytes(11);
    if(bytes>128*MIB||bytes>freebytes/48 ||
       freebytes < 4*MIB+(uint64_t)(c->rows[p.n]-matrix.base)*640+(uint64_t)p.n*256) {
        record("PRECISION_PRECHECK decision=default reason=headroom");return false;
    }
    TrialPair *v=malloc((size_t)bytes);
    if(!v){record("PRECISION_PRECHECK decision=default reason=workspace");return false;}
    double lam=0,amp=0,load=0;
    const char *skip=precision_trial(&p,c,v,&lam,&amp,&load);
    free(v);
    /* Empirical crossover 2^21, gated by a soft Ritz mode (2^-20). */
    const bool direct=!skip&&amp>=2097152.0&&lam<=9.5367431640625e-7;
    QueryPerformanceCounter(&t1);
    record("PRECISION_PRECHECK decision=%s reason=%s ritz=%.12g amplification=%.12g coupling=%.9g bytes=%llu ms=%.4f",
           skip?"default":(direct?"fp64":"mixed"),skip?skip:"projected_bending",lam,amp,load,
           (unsigned long long)bytes,1000.0*(double)(t1.QuadPart-t0.QuadPart)/(double)freq.QuadPart);
    return direct;
}


